import { useEffect, useRef, useState } from 'react'
import { MachinePanel } from './Panels'
import { Scene } from './Scene'
import { REPLAYS, useFeed } from './useFeed'

const wait = (ms: number) => new Promise((r) => setTimeout(r, ms))
const qs = new URLSearchParams(location.search)
const VIDEO = qs.has('video') // recording layout: console hidden, scenario from ?autoplay=
const AUTOPLAY = qs.get('autoplay')

function Key({ children, onClick, tone = 'default', disabled }: {
  children: React.ReactNode
  onClick: () => void
  tone?: 'default' | 'fire' | 'fault'
  disabled?: boolean
}) {
  const t = {
    default: 'bg-white/[0.06] hover:bg-white/[0.12] text-white ring-white/10',
    fire: 'bg-amber-400 hover:bg-amber-300 text-black ring-amber-200 font-bold',
    fault: 'bg-rose-500/15 hover:bg-rose-500/30 text-rose-200 ring-rose-400/40',
  }[tone]
  return (
    <button
      disabled={disabled}
      onClick={onClick}
      className={`rounded-md px-3 py-1.5 font-mono text-[12px] tracking-wide ring-1 transition active:scale-[0.97] disabled:cursor-not-allowed disabled:opacity-30 ${t}`}
    >
      {children}
    </button>
  )
}

export default function App() {
  const feed = useFeed()
  const { frame, source } = feed
  const live = source === 'live'
  const [busy, setBusy] = useState<string | null>(null)
  const cancel = useRef(0)

  const script = async (name: string, steps: Array<[string, string, number]>) => {
    const id = ++cancel.current
    setBusy(name)
    for (const [kind, arg, delay] of steps) {
      if (cancel.current !== id) break
      if (kind === 'cmd') await feed.command(arg)
      else await feed.fault(arg)
      await wait(delay)
    }
    if (cancel.current === id) setBusy(null)
  }

  const race = () =>
    script('race', [
      ['fault', 'recover', 600],
      ['cmd', 'reset', 400],
      ['cmd', 'mode x', 500],
      ['cmd', 'dose 200', 900],
      ['cmd', 'mode e', 9000], // fast operator edit, inside the legacy setup window
      ['cmd', 'beam', 0],
    ])

  const killMidBeam = (fault: string) =>
    script(fault, [
      ['fault', 'recover', 600],
      ['cmd', 'reset', 400],
      ['cmd', 'mode x', 300],
      ['cmd', 'dose 800', 2300],
      ['cmd', 'beam', 1800],
      ['fault', fault, 0],
    ])

  const started = useRef(false)
  useEffect(() => {
    if (!live || !AUTOPLAY || started.current) return
    started.current = true
    window.setTimeout(() => {
      if (AUTOPLAY === 'race') race()
      else if (AUTOPLAY === 'kill') killMidBeam('kill-dosimetry')
      else if (AUTOPLAY === 'hang') killMidBeam('hang-dosimetry')
    }, 1500)
  })

  return (
    <div className="flex h-full flex-col bg-[#07090c] text-white">
      <header className="flex items-center justify-between border-b border-white/[0.06] px-6 py-3">
        <div className="flex items-center gap-4">
          <div className="font-display text-[19px] font-bold tracking-tight">
            LINAC <span className="text-[#3ee6a8]">Sentinel</span>
          </div>
          <span className="hidden font-mono text-[11px] text-white/40 md:inline">
            same keystrokes · two controllers · one QNX 8.0 target
          </span>
        </div>
        <div className="flex items-center gap-3">
          <span className="rounded border border-amber-300/40 bg-amber-300/10 px-2 py-0.5 font-mono text-[10px] font-semibold tracking-[0.18em] text-amber-200">
            SIMULATION ONLY · NOT FOR CLINICAL USE
          </span>
          <span
            className={`flex items-center gap-1.5 rounded px-2 py-0.5 font-mono text-[10px] tracking-[0.15em] ring-1 ${
              live ? 'text-emerald-300 ring-emerald-400/40' : 'text-sky-300 ring-sky-400/40'
            }`}
          >
            <span className={`h-1.5 w-1.5 rounded-full ${live ? 'animate-pulse bg-emerald-400' : 'bg-sky-400'}`} />
            {live ? 'LIVE · QNX TARGET' : source === 'replay' ? 'REPLAY OF A RECORDED QNX RUN' : 'CONNECTING…'}
          </span>
        </div>
      </header>

      <main className="grid min-h-0 flex-1 grid-cols-1 lg:grid-cols-[1fr_400px]">
        <div className="relative min-h-[420px]">
          <Scene legacy={frame?.legacy ?? null} sentinel={frame?.sentinel ?? null} />
          <div className="pointer-events-none absolute inset-x-0 top-0 grid grid-cols-2 px-6 pt-6 text-center">
            {[
              ['Legacy controller', 'single loop · no interlock', '#ff6b4a'],
              ['LINAC Sentinel', 'QNX 8.0 · interlocked', '#3ee6a8'],
            ].map(([t, s, c]) => (
              <div key={t}>
                <div className="font-display text-[24px] font-semibold tracking-tight text-white">{t}</div>
                <div className="font-mono text-[12px] uppercase tracking-[0.22em]" style={{ color: c }}>{s}</div>
              </div>
            ))}
          </div>
          <div className="pointer-events-none absolute inset-x-0 bottom-0 flex justify-center gap-6 p-4">
            {(['legacy', 'sentinel'] as const).map((k) => {
              const m = frame?.[k]
              return (
                <div
                  key={k}
                  className="max-w-[46%] truncate rounded-md bg-black/60 px-3 py-1.5 font-mono text-[12px] text-white/80 backdrop-blur"
                >
                  <span style={{ color: k === 'legacy' ? '#ff6b4a' : '#3ee6a8' }}>
                    {k === 'legacy' ? 'legacy' : 'sentinel'} ›
                  </span>{' '}
                  {m?.message ?? '—'}
                </div>
              )
            })}
          </div>
        </div>

        <aside className="flex min-h-0 flex-col gap-3 overflow-y-auto border-l border-white/[0.06] p-4">
          <section className={`panel flex flex-col gap-3 ${VIDEO ? 'hidden' : ''}`}>
            {live ? (
              <>
                <div>
                  <div className="label">Operator console · sent to both machines</div>
                  <div className="mt-2 flex flex-wrap gap-1.5">
                    <Key onClick={() => feed.command('mode x')}>MODE X</Key>
                    <Key onClick={() => feed.command('mode e')}>MODE E</Key>
                    <Key onClick={() => feed.command('dose 200')}>DOSE 200</Key>
                    <Key tone="fire" onClick={() => feed.command('beam')}>BEAM</Key>
                    <Key onClick={() => feed.command('stop')}>STOP</Key>
                    <Key onClick={() => feed.command('reset')}>RESET</Key>
                  </div>
                </div>
                <div>
                  <div className="label">Scenarios</div>
                  <div className="mt-2 flex flex-wrap gap-1.5">
                    <Key tone="fire" disabled={!!busy} onClick={race}>▶ Fast operator edit</Key>
                    <Key tone="fault" disabled={!!busy} onClick={() => killMidBeam('kill-dosimetry')}>▶ Kill dosimetry mid-beam</Key>
                    <Key tone="fault" disabled={!!busy} onClick={() => killMidBeam('hang-dosimetry')}>▶ Hang dosimetry mid-beam</Key>
                  </div>
                </div>
                <div>
                  <div className="label">Fault injection · QNX processes</div>
                  <div className="mt-2 flex flex-wrap gap-1.5">
                    <Key tone="fault" onClick={() => feed.fault('kill-dosimetry')}>slay dosimetry</Key>
                    <Key tone="fault" onClick={() => feed.fault('kill-turntable')}>slay turntable</Key>
                    <Key tone="fault" onClick={() => feed.fault('hang-dosimetry')}>SIGSTOP dosimetry</Key>
                    <Key onClick={() => feed.fault('recover')}>recover</Key>
                  </div>
                </div>
                {busy && <div className="font-mono text-[11px] text-amber-200/80">running scenario: {busy}…</div>}
              </>
            ) : (
              <>
                <div className="label">Recorded QNX runs</div>
                <div className="flex flex-wrap gap-1.5">
                  {REPLAYS.map((r) => (
                    <Key
                      key={r.id}
                      tone={feed.replayId === r.id ? 'fire' : 'default'}
                      onClick={() => feed.setReplayId(r.id)}
                    >
                      {r.label}
                    </Key>
                  ))}
                </div>
                <div className="h-1 overflow-hidden rounded-full bg-white/10">
                  <div className="h-full bg-sky-400" style={{ width: `${feed.progress * 100}%` }} />
                </div>
                <p className="text-[12px] leading-relaxed text-white/50">
                  Frames recorded from both controllers running on QNX 8.0 in QEMU. Run it
                  yourself and this page drives the real target. See the README.
                </p>
                {['localhost', '127.0.0.1'].includes(location.hostname) && (
                  <Key onClick={feed.goLive}>Connect to QNX bridge</Key>
                )}
              </>
            )}
          </section>
          <MachinePanel kind="legacy" m={frame?.legacy ?? null} />
          <MachinePanel kind="sentinel" m={frame?.sentinel ?? null} />
        </aside>
      </main>
    </div>
  )
}
