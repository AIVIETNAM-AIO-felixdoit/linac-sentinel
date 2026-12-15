// Shape of one frame from the QNX bridge (qnx/src/bridge.c).

export type MachineState =
  | 'IDLE' | 'SETUP' | 'READY' | 'BEAM' | 'COMPLETE' | 'REFUSED' | 'FAULT' | 'MALFUNCTION'

export interface Machine {
  state: MachineState
  mode: number        // 0 none, 1 X-ray, 2 electron (operator screen)
  current: number     // mode the accelerator current is set for
  tt: number          // 0 field light, 1 X-ray target, 2 electron scan
  ttMoving: number
  target: number      // prescribed cGy
  dose: number        // delivered cGy
  beam: number
  gen: number
  ttAlive: number
  dosiAlive: number
  ttAck: number
  dosiAck: number
  faults: number
  deadlineMet: number
  seq: number
  message: string
  log: string[]
}

export interface Frame {
  t: number
  sentinel: Machine | null
  legacy: Machine | null
}

export const MODE = ['—', 'X-RAY', 'ELECTRON']
export const POS = ['FIELD LIGHT', 'X-RAY TARGET', 'ELECTRON SCAN']
export const posForMode = (m: number) => (m === 1 ? 1 : m === 2 ? 2 : 0)

/** Raw X-ray current with no target in the beam path. */
export const isOverdosePath = (m: Machine) => m.current === 1 && m.tt !== 1
