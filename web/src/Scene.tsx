import { Canvas, useFrame } from '@react-three/fiber'
import { ContactShadows, OrbitControls, RoundedBox } from '@react-three/drei'
import { Bloom, EffectComposer, Vignette } from '@react-three/postprocessing'
import { useRef } from 'react'
import * as THREE from 'three'
import type { Machine } from './types'
import { isOverdosePath } from './types'

const SHELL = '#d9dde3'
const TRIM = '#2a3038'

/** Turntable angle for each position: field light, X-ray target, electron scan. */
const TT_ANGLE = [0, (2 * Math.PI) / 3, (4 * Math.PI) / 3]
const SLOT_COLOR = ['#f5d76e', '#c0c6cf', '#5ab0ff']

function Turntable({ m }: { m: Machine | null }) {
  const ref = useRef<THREE.Group>(null)
  useFrame((_, dt) => {
    if (!ref.current || !m) return
    const target = TT_ANGLE[m.tt] ?? 0
    if (m.ttMoving) {
      ref.current.rotation.y += dt * 1.6
    } else {
      const cur = ref.current.rotation.y % (Math.PI * 2)
      let d = target - cur
      d = Math.atan2(Math.sin(d), Math.cos(d))
      ref.current.rotation.y = cur + d * Math.min(1, dt * 6)
    }
  })
  return (
    <group ref={ref} position={[0, -0.42, 0]}>
      <mesh>
        <cylinderGeometry args={[0.46, 0.46, 0.08, 48]} />
        <meshStandardMaterial color={TRIM} metalness={0.6} roughness={0.35} />
      </mesh>
      {[0, 1, 2].map((i) => (
        <mesh
          key={i}
          position={[Math.sin(-TT_ANGLE[i]) * 0.28, -0.05, Math.cos(-TT_ANGLE[i]) * 0.28]}
        >
          <cylinderGeometry args={[0.1, 0.1, 0.04, 24]} />
          <meshStandardMaterial
            color={SLOT_COLOR[i]}
            emissive={SLOT_COLOR[i]}
            emissiveIntensity={0.5}
          />
        </mesh>
      ))}
    </group>
  )
}

function Beam({ m }: { m: Machine | null }) {
  const mat = useRef<THREE.MeshBasicMaterial>(null)
  const light = useRef<THREE.PointLight>(null)
  const on = !!m?.beam
  const overdose = !!m && on && isOverdosePath(m)
  const color = overdose ? '#ff2a2a' : m?.current === 2 ? '#47b8ff' : '#e8f1ff'
  useFrame(({ clock }) => {
    const f = overdose ? 0.75 + Math.sin(clock.elapsedTime * 40) * 0.25 : 0.55
    if (mat.current) mat.current.opacity = on ? f * (overdose ? 0.9 : 0.45) : 0
    if (light.current) light.current.intensity = on ? (overdose ? 14 : 4) * f : 0
  })
  return (
    <group position={[0, 1.55, 0]}>
      <mesh>
        <coneGeometry args={[overdose ? 0.5 : 0.34, 1.5, 48, 1, true]} />
        <meshBasicMaterial
          ref={mat}
          color={color}
          transparent
          opacity={0}
          blending={THREE.AdditiveBlending}
          depthWrite={false}
          side={THREE.DoubleSide}
        />
      </mesh>
      <pointLight ref={light} position={[0, -0.6, 0]} color={color} distance={4} />
    </group>
  )
}

function Patient({ m }: { m: Machine | null }) {
  const glow = useRef<THREE.MeshStandardMaterial>(null)
  const ratio = m && m.target ? m.dose / m.target : 0
  const hot = ratio > 1.5
  useFrame(({ clock }) => {
    if (!glow.current) return
    const pulse = hot ? 0.7 + Math.sin(clock.elapsedTime * 6) * 0.3 : 1
    glow.current.emissiveIntensity = Math.min(6, ratio * (hot ? 3 : 1.2)) * pulse
  })
  return (
    <group position={[0, 0.82, 0]}>
      {/* couch */}
      <RoundedBox args={[0.8, 0.12, 3.2]} radius={0.04} position={[0, -0.12, 0.6]}>
        <meshStandardMaterial color="#1e242c" roughness={0.6} />
      </RoundedBox>
      <mesh position={[0, -0.5, 1.4]}>
        <boxGeometry args={[0.35, 0.7, 0.5]} />
        <meshStandardMaterial color={TRIM} />
      </mesh>
      {/* patient (abstract) */}
      <mesh rotation={[Math.PI / 2, 0, 0]} position={[0, 0.1, 0.55]}>
        <capsuleGeometry args={[0.2, 1.4, 8, 24]} />
        <meshStandardMaterial color="#8b96a5" roughness={0.8} />
      </mesh>
      <mesh position={[0, 0.12, -0.45]}>
        <sphereGeometry args={[0.15, 24, 24]} />
        <meshStandardMaterial color="#8b96a5" roughness={0.8} />
      </mesh>
      {/* treatment field */}
      <mesh position={[0, 0.27, 0]} rotation={[-Math.PI / 2, 0, 0]}>
        <circleGeometry args={[0.2, 32]} />
        <meshStandardMaterial
          ref={glow}
          color={hot ? '#ff3b3b' : '#ffb347'}
          emissive={hot ? '#ff1a1a' : '#ff9b2f'}
          emissiveIntensity={0}
          transparent
          opacity={0.95}
        />
      </mesh>
    </group>
  )
}

function Linac({ m, x, accent }: { m: Machine | null; x: number; accent: string }) {
  const head = useRef<THREE.Group>(null)
  useFrame(({ clock }) => {
    if (head.current && m?.beam) {
      head.current.position.x = Math.sin(clock.elapsedTime * 60) * 0.003
    }
  })
  return (
    <group position={[x, 0, 0]}>
      {/* stand */}
      <RoundedBox args={[1.5, 3.4, 1.1]} radius={0.12} position={[0, 1.7, -1.6]}>
        <meshStandardMaterial color={SHELL} roughness={0.35} metalness={0.1} />
      </RoundedBox>
      <mesh position={[0, 2.5, -1.03]}>
        <cylinderGeometry args={[0.55, 0.55, 0.06, 48]} />
        <meshStandardMaterial color={accent} emissive={accent} emissiveIntensity={0.35} />
      </mesh>
      {/* gantry arm + head */}
      <group ref={head}>
        <RoundedBox args={[1.1, 0.55, 1.9]} radius={0.1} position={[0, 2.95, -0.55]}>
          <meshStandardMaterial color={SHELL} roughness={0.35} />
        </RoundedBox>
        <group position={[0, 2.62, 0]}>
          <mesh>
            <cylinderGeometry args={[0.55, 0.62, 0.75, 48]} />
            <meshStandardMaterial color={SHELL} roughness={0.35} />
          </mesh>
          <Turntable m={m} />
        </group>
      </group>
      <Beam m={m} />
      <Patient m={m} />
    </group>
  )
}

export function Scene({ legacy, sentinel }: { legacy: Machine | null; sentinel: Machine | null }) {
  return (
    <Canvas
      shadows
      dpr={[1, 2]}
      camera={{ position: [0, 4.4, 11.5], fov: 36 }}
      gl={{ antialias: true }}
    >
      <color attach="background" args={['#07090c']} />
      <fog attach="fog" args={['#07090c', 10, 22]} />
      <ambientLight intensity={0.35} />
      <directionalLight position={[4, 8, 6]} intensity={1.4} castShadow />
      <spotLight position={[-6, 7, 2]} angle={0.5} penumbra={1} intensity={30} color="#9fb7ff" />
      <mesh rotation={[-Math.PI / 2, 0, 0]} receiveShadow>
        <planeGeometry args={[40, 40]} />
        <meshStandardMaterial color="#0d1015" roughness={0.9} />
      </mesh>
      <gridHelper args={[40, 80, '#1b2230', '#121821']} position={[0, 0.002, 0]} />
      <ContactShadows position={[0, 0.01, 0]} opacity={0.6} scale={16} blur={2.4} far={4} />

      <Linac m={legacy} x={-2.7} accent="#ff6b4a" />
      <Linac m={sentinel} x={2.7} accent="#3ee6a8" />

      <OrbitControls
        target={[0, 1.9, 0]}
        enablePan={false}
        minDistance={6}
        maxDistance={16}
        minPolarAngle={0.6}
        maxPolarAngle={1.45}
      />
      <EffectComposer>
        <Bloom intensity={1.1} luminanceThreshold={0.45} mipmapBlur />
        <Vignette darkness={0.55} offset={0.3} />
      </EffectComposer>
    </Canvas>
  )
}
