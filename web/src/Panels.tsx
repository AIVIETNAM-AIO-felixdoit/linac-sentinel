import type { Machine, MachineState } from './types'
import { MODE, POS, isOverdosePath, posForMode } from './types'

const STATE_STYLE: Record<MachineState, string> = {
  IDLE: 'bg-white/5 text-white/60 ring-white/10',
  SETUP: 'bg-amber-400/10 text-amber-300 ring-amber-400/30',
  READY: 'bg-sky-400/10 text-sky-300 ring-sky-400/30',
  BEAM: 'bg-white text-black ring-white',
  COMPLETE: 'bg-emerald-400/15 text-emerald-300 ring-emerald-400/40',
  REFUSED: 'bg-amber-500/15 text-amber-200 ring-amber-400/50',
  FAULT: 'bg-rose-500/20 text-rose-200 ring-rose-400/60',
  MALFUNCTION: 'bg-rose-600 text-white ring-rose-300 animate-pulse',
}

function Row({ label, value, bad }: { label: string; value: string; bad?: boolean }) {
  return (
    <div className="flex items-baseline justify-between gap-3 border-b border-white/5 py-1.5">
      <span className="text-[11px] uppercase tracking-[0.14em] text-white/45">{label}</span>
      <span className={`font-mono text-[13px] ${bad ? 'text-rose-300' : 'text-white/90'}`}>
        {value}
        {bad && <span className="ml-2 rounded bg-rose-500/25 px-1.5 text-[10px] text-rose-200">MISMATCH</span>}
      </span>
    </div>
  )
}

function Chip({ ok, warn, label, value }: { ok: boolean; warn?: boolean; label: string; value: string }) {
  const c = ok ? 'text-emerald-300 ring-emerald-400/30' : warn ? 'text-amber-300 ring-amber-400/30' : 'text-rose-300 ring-rose-400/40'
  return (
    <div className={`flex-1 rounded-md px-2.5 py-1.5 ring-1 ${c}`}>
      <div className="text-[10px] uppercase tracking-[0.14em] text-white/40">{label}</div>
      <div className="font-mono text-[12px]">{value}</div>
    </div>
  )
}

export function MachinePanel({
  m,
  kind,
}: {
  m: Machine | null
  kind: 'legacy' | 'sentinel'
}) {
  const accent = kind === 'legacy' ? '#ff6b4a' : '#3ee6a8'
  const title = kind === 'legacy' ? 'Legacy controller' : 'LINAC Sentinel · QNX'
  if (!m)
    return (
      <div className="panel flex min-h-40 items-center justify-center text-sm text-white/40">
        {title}: process not reachable
      </div>
    )

  const ratio = m.target ? m.dose / m.target : 0
  const over = ratio > 1.05
  const ttBad = !!m.mode && !m.ttMoving && m.tt !== posForMode(m.mode)
  const curBad = !!m.mode && m.current !== m.mode
  const pathBad = isOverdosePath(m) && !!m.mode

  return (
    <div className="panel flex flex-col gap-3">
      <div className="flex items-center justify-between">
        <div className="flex items-center gap-2">
          <span className="h-2.5 w-2.5 rounded-full" style={{ background: accent, boxShadow: `0 0 12px ${accent}` }} />
          <span className="font-display text-[15px] font-semibold text-white">{title}</span>
        </div>
        <span className={`rounded px-2 py-0.5 font-mono text-[11px] font-semibold tracking-wider ring-1 ${STATE_STYLE[m.state]}`}>
          {m.state === 'BEAM' ? 'BEAM ON' : m.state}
        </span>
      </div>

      <div>
        <Row label="Operator screen" value={MODE[m.mode]} />
        <Row label="Accelerator current" value={MODE[m.current]} bad={curBad || (pathBad && !curBad && m.current !== m.mode)} />
        <Row
          label="In beam path"
          value={m.ttMoving ? 'rotating…' : POS[m.tt]}
          bad={ttBad || (pathBad && !ttBad)}
        />
      </div>

      <div>
        <div className="flex items-baseline justify-between">
          <span className="text-[11px] uppercase tracking-[0.14em] text-white/45">Delivered dose</span>
          <span className="font-mono text-[12px] text-white/50">prescribed {m.target || '—'} cGy</span>
        </div>
        <div className={`font-display text-[34px] font-bold leading-tight tabular-nums ${over ? 'text-rose-400' : 'text-white'}`}>
          {m.dose.toFixed(1)}
          <span className="ml-1 text-[15px] font-medium text-white/40">cGy</span>
          {over && (
            <span className="ml-3 align-middle font-mono text-[14px] text-rose-300">
              ×{ratio.toFixed(1)} prescribed
            </span>
          )}
        </div>
        <div className="mt-1 h-1.5 overflow-hidden rounded-full bg-white/10">
          <div
            className="h-full rounded-full transition-[width] duration-100"
            style={{
              width: `${Math.min(100, ratio * 100)}%`,
              background: over ? '#ff3b3b' : accent,
            }}
          />
        </div>
      </div>

      {kind === 'sentinel' ? (
        <div className="flex gap-2">
          <Chip
            label="Turntable"
            ok={!!m.ttAlive && !!m.ttAck}
            warn={!!m.ttAlive}
            value={!m.ttAlive ? 'OFFLINE' : m.ttAck ? `confirmed gen ${m.gen}` : 'not confirmed'}
          />
          <Chip
            label="Dosimetry"
            ok={!!m.dosiAlive && !!m.dosiAck}
            warn={!!m.dosiAlive}
            value={!m.dosiAlive ? 'OFFLINE' : m.dosiAck ? `confirmed gen ${m.gen}` : 'not confirmed'}
          />
          <Chip
            label="Trips"
            ok={!!m.deadlineMet}
            value={`${m.faults} · deadline ${m.deadlineMet ? 'PASS' : 'FAIL'}`}
          />
        </div>
      ) : (
        <div className="flex gap-2">
          <Chip label="Interlock" ok={false} value="none (setup flag only)" />
          <Chip label="Edit during setup" ok={false} value="not re-read" />
        </div>
      )}

      <div className="rounded-md bg-black/40 p-2 font-mono text-[11px] leading-[1.55] text-white/60">
        {m.log.slice(-5).map((l, i, a) => (
          <div
            key={i}
            className={`truncate ${i === a.length - 1 ? 'text-white/90' : ''} ${/TRIP|REFUSED|MALFUNCTION/.test(l) ? 'text-rose-300' : ''}`}
          >
            {l}
          </div>
        ))}
      </div>
    </div>
  )
}
