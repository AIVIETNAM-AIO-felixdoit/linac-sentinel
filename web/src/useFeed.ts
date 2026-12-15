import { useCallback, useEffect, useRef, useState } from 'react'
import type { Frame } from './types'

export type Source = 'connecting' | 'live' | 'replay'

export const REPLAYS = [
  { id: 'race', label: 'Race condition', file: 'replay/race.jsonl' },
  { id: 'kill', label: 'Process killed mid-beam', file: 'replay/kill.jsonl' },
  { id: 'hang', label: 'Process hung mid-beam', file: 'replay/hang.jsonl' },
] as const

const params = new URLSearchParams(location.search)
const BRIDGE = params.get('bridge') ?? 'http://127.0.0.1:8080'
const AT = params.has('at') ? Number(params.get('at')) * 1000 : null // freeze replay at t seconds
const START_REPLAY = params.get('scenario')
// Frame-exact capture: the recorder sets window.__t (ms) before each screenshot.
const EXT_CLOCK = params.has('extclock')
const FORCE_REPLAY =
  params.has('replay') || !['localhost', '127.0.0.1'].includes(location.hostname)

/**
 * Live: Server-Sent Events from the bridge process on the QNX target.
 * Replay: frames recorded from a real QNX run (scripts/record.sh), played
 * back on their original timestamps. The hosted demo is always a replay.
 */
export function useFeed() {
  const [source, setSource] = useState<Source>(FORCE_REPLAY ? 'replay' : 'connecting')
  const [frame, setFrame] = useState<Frame | null>(null)
  const [replayId, setReplayId] = useState<string>(
    REPLAYS.some((r) => r.id === START_REPLAY) ? START_REPLAY! : REPLAYS[0].id,
  )
  const [progress, setProgress] = useState(0)
  const [lastReply, setLastReply] = useState<string>('')

  // Live stream.
  useEffect(() => {
    if (source === 'replay') return
    const es = new EventSource(`${BRIDGE}/events`)
    const fallback = window.setTimeout(() => {
      if (source === 'connecting') {
        es.close()
        setSource('replay')
      }
    }, 4000)
    es.onmessage = (e) => {
      setFrame(JSON.parse(e.data))
      setSource('live')
    }
    // EventSource retries on its own; only the timeout above falls back.
    return () => {
      window.clearTimeout(fallback)
      es.close()
    }
  }, [source])

  // Replay of a recorded QNX run.
  const restart = useRef(0)
  const [replayNonce, setReplayNonce] = useState(0)
  useEffect(() => {
    if (source !== 'replay') return
    let raf = 0
    let alive = true
    const file = REPLAYS.find((r) => r.id === replayId)!.file
    fetch(file)
      .then((r) => r.text())
      .then((txt) => {
        const frames: Frame[] = txt
          .split('\n')
          .filter(Boolean)
          .map((l) => JSON.parse(l))
        if (!frames.length || !alive) return
        const t0 = frames[0].t
        const span = frames[frames.length - 1].t - t0
        const start = performance.now()
        restart.current = start
        let i = 0
        const step = () => {
          if (!alive) return
          const ext = (window as unknown as { __t?: number }).__t
          const el = AT ?? (EXT_CLOCK ? (ext ?? 0) : performance.now() - start)
          while (i < frames.length - 1 && frames[i + 1].t - t0 <= el) i++
          setFrame(frames[i])
          setProgress(span ? Math.min(1, el / span) : 1)
          if (AT !== null) return
          if (EXT_CLOCK || el < span + 4000) raf = requestAnimationFrame(step)
          else setReplayNonce((n) => n + 1) // loop
        }
        raf = requestAnimationFrame(step)
      })
    return () => {
      alive = false
      cancelAnimationFrame(raf)
    }
  }, [source, replayId, replayNonce])

  const send = useCallback(
    async (path: string) => {
      if (source !== 'live') return
      try {
        const r = await fetch(`${BRIDGE}/${path}`)
        setLastReply(await r.text())
      } catch {
        setLastReply('bridge unreachable')
      }
    },
    [source],
  )

  const command = useCallback((c: string) => send(`cmd?c=${encodeURIComponent(c)}`), [send])
  const fault = useCallback((k: string) => send(`fault?k=${k}`), [send])

  return {
    source,
    frame,
    command,
    fault,
    lastReply,
    replayId,
    setReplayId: (id: string) => {
      setReplayId(id)
      setReplayNonce((n) => n + 1)
    },
    progress,
    goLive: () => setSource('connecting'),
  }
}
