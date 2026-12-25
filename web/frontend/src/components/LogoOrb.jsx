'use client'

import { useEffect, useRef } from 'react'

// Port of the desktop app's animated LogoOrb: a 105-dot 3D Fibonacci sphere
// that morphs into the two entangled crescents of the brand mark over an
// 8240ms cycle. Idle renders the static dot-matrix logo.
const LOGO_COORDS = [
  // Upper-left crescent
  [12.21, 3.36], [11.12, 3.09], [10.00, 3.00], [9.10, 3.06], [8.02, 3.29],
  [6.96, 3.69], [6.00, 4.25], [5.14, 4.96], [4.53, 5.63], [3.91, 6.55],
  [3.44, 7.57], [3.13, 8.64], [3.00, 9.75], [3.03, 10.65], [3.22, 11.75],
  // Lower-right crescent (180-degree symmetric partner)
  [7.79, 16.64], [8.88, 16.91], [10.00, 17.00], [10.90, 16.94], [11.98, 16.71],
  [13.04, 16.31], [14.00, 15.75], [14.86, 15.04], [15.47, 14.37], [16.09, 13.45],
  [16.56, 12.43], [16.87, 11.36], [17.00, 10.25], [16.97, 9.35], [16.78, 8.25],
]
const DOT_COUNT = 105

const SPHERE = []
for (let i = 0; i < DOT_COUNT; i += 1) {
  const y = 1 - (i / (DOT_COUNT - 1)) * 2
  const r = Math.sqrt(Math.max(0, 1 - y * y))
  const theta = Math.PI * (3 - Math.sqrt(5)) * i
  SPHERE.push({ x: Math.cos(theta) * r, y, z: Math.sin(theta) * r })
}
const TARGET_INDEX = new Array(DOT_COUNT).fill(-1)
for (let j = 0; j < LOGO_COORDS.length; j += 1) {
  const index = Math.floor((j * DOT_COUNT) / LOGO_COORDS.length)
  if (index >= 0 && index < DOT_COUNT) TARGET_INDEX[index] = j
}

function easeMorph(x) {
  return x < 0.5 ? 4 * x * x * x : 1 - ((-2 * x + 2) ** 3) / 2
}

function drawOrb(ctx, running, startedMs, color) {
  ctx.clearRect(0, 0, 20, 20)
  ctx.fillStyle = color || (running ? '#ffffff' : '#8a8a8a')
  if (!running) {
    ctx.globalAlpha = 0.9
    for (const [x, y] of LOGO_COORDS) {
      ctx.beginPath()
      ctx.arc(x, y, 0.72, 0, Math.PI * 2)
      ctx.fill()
    }
    ctx.globalAlpha = 1
    return
  }

  const now = Date.now()
  const elapsed = ((now - startedMs) % 8240 + 8240) % 8240
  let morph = 0
  if (elapsed < 5000) morph = 0
  else if (elapsed < 6296) morph = easeMorph((elapsed - 5000) / 1296)
  else if (elapsed < 7160) morph = 1
  else if (elapsed < 7952) morph = 1 - easeMorph((elapsed - 7160) / 792)
  else morph = 0

  const angle = (now / 2500) * 2 * Math.PI
  const cosA = Math.cos(angle)
  const sinA = Math.sin(angle)
  ctx.globalAlpha = 1
  for (let i = 0; i < DOT_COUNT; i += 1) {
    const sp = SPHERE[i]
    const orbX = 10 + 8.5 * (sp.x * cosA + sp.z * sinA)
    const orbY = 10 - 8.5 * sp.y
    const depth = (-sp.x * sinA + sp.z * cosA + 1) * 0.5
    const orbOpacity = i % 3 === 0 ? 0.35 + 0.6 * depth : 0

    const stagger = morph === 0 || morph === 1
      ? morph
      : Math.min(1, Math.max(0, morph + (i / DOT_COUNT - 0.5) * 0.06))
    const targetIndex = TARGET_INDEX[i]
    const isTarget = targetIndex >= 0
    const target = isTarget ? LOGO_COORDS[targetIndex] : [orbX, orbY]
    const dx = target[0] - orbX
    const dy = target[1] - orbY
    const len = Math.hypot(dx, dy)
    const invLen = len > 1e-6 ? 1 / len : 1
    const arc = Math.sin(Math.PI * stagger) * 0.45 * (i % 2 ? 1 : -1)
    const px = orbX + dx * stagger - dy * invLen * arc
    const py = orbY + dy * stagger + dx * invLen * arc
    const alpha = orbOpacity + ((isTarget ? 1 : 0) - orbOpacity) * stagger
    if (alpha <= 0.02) continue
    ctx.globalAlpha = alpha
    ctx.beginPath()
    ctx.arc(px, py, 0.65, 0, Math.PI * 2)
    ctx.fill()
  }
  ctx.globalAlpha = 1
}

export default function LogoOrb({ size = 20, running = false, color = '', className = '' }) {
  const canvasRef = useRef(null)
  const startedRef = useRef(Date.now())

  useEffect(() => {
    const canvas = canvasRef.current
    if (!canvas) return undefined
    const ctx = canvas.getContext('2d')
    if (!ctx) return undefined
    const dpr = window.devicePixelRatio || 1
    const pixelSize = Math.max(1, Math.round(size * dpr))
    if (canvas.width !== pixelSize) canvas.width = pixelSize
    if (canvas.height !== pixelSize) canvas.height = pixelSize
    const scale = pixelSize / 20
    ctx.setTransform(scale, 0, 0, scale, 0, 0)

    let raf = 0
    const motionOn = () => !document.body.classList.contains('no-motion')
    const renderStatic = () => {
      ctx.setTransform(scale, 0, 0, scale, 0, 0)
      drawOrb(ctx, false, startedRef.current, color)
    }
    const loop = () => {
      if (!running || !motionOn()) {
        renderStatic()
        return
      }
      ctx.setTransform(scale, 0, 0, scale, 0, 0)
      drawOrb(ctx, true, startedRef.current, color)
      raf = requestAnimationFrame(loop)
    }
    if (running) startedRef.current = Date.now()
    if (running && motionOn()) raf = requestAnimationFrame(loop)
    else renderStatic()

    const observer = new MutationObserver(() => {
      cancelAnimationFrame(raf)
      if (running && motionOn()) raf = requestAnimationFrame(loop)
      else renderStatic()
    })
    observer.observe(document.body, { attributes: true, attributeFilter: ['class'] })

    return () => {
      cancelAnimationFrame(raf)
      observer.disconnect()
    }
  }, [running, size, color])

  return (
    <canvas
      ref={canvasRef}
      className={'logo-orb ' + className}
      style={{ width: size, height: size, display: 'block', flexShrink: 0 }}
      aria-hidden="true"
    />
  )
}
