'use client'

import { useCallback, useEffect, useRef, useState } from 'react'

// Full-screen image previewer for pasted/uploaded images and image artifacts:
// zoom (buttons, wheel, +/- keys), drag-to-pan when zoomed, reset on
// double-click, download and Esc/backdrop close.
export default function ImageViewer({ image, onClose }) {
  const [scale, setScale] = useState(1)
  const [offset, setOffset] = useState({ x: 0, y: 0 })
  const [dragging, setDragging] = useState(false)
  const stageRef = useRef(null)
  const dragRef = useRef(null)

  const clampScale = (value) => Math.min(6, Math.max(0.25, value))
  const zoomBy = useCallback((factor) => {
    setScale((current) => clampScale(current * factor))
  }, [])
  const reset = useCallback(() => {
    setScale(1)
    setOffset({ x: 0, y: 0 })
  }, [])

  useEffect(() => {
    reset()
  }, [image?.src, reset])

  useEffect(() => {
    const onKey = (event) => {
      if (event.key === 'Escape') { event.preventDefault(); onClose?.(); return }
      if (event.key === '+' || event.key === '=') { event.preventDefault(); zoomBy(1.25) }
      else if (event.key === '-' || event.key === '_') { event.preventDefault(); zoomBy(0.8) }
      else if (event.key === '0') { event.preventDefault(); reset() }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [onClose, zoomBy, reset])

  useEffect(() => {
    const stage = stageRef.current
    if (!stage) return undefined
    const onWheel = (event) => {
      event.preventDefault()
      const factor = event.deltaY < 0 ? 1.12 : 1 / 1.12
      setScale((current) => clampScale(current * factor))
    }
    stage.addEventListener('wheel', onWheel, { passive: false })
    return () => stage.removeEventListener('wheel', onWheel)
  }, [])

  useEffect(() => {
    const previous = document.body.style.overflow
    document.body.style.overflow = 'hidden'
    return () => { document.body.style.overflow = previous }
  }, [])

  if (!image) return null

  const download = () => {
    const href = image.downloadUrl || image.src
    if (!href) return
    const anchor = document.createElement('a')
    anchor.href = href
    anchor.download = image.name || 'image'
    anchor.rel = 'noopener'
    document.body.appendChild(anchor)
    anchor.click()
    anchor.remove()
  }

  const onPointerDown = (event) => {
    if (event.button !== 0) return
    if (scale <= 1) return
    event.currentTarget.setPointerCapture?.(event.pointerId)
    dragRef.current = { x: event.clientX, y: event.clientY, ox: offset.x, oy: offset.y }
    setDragging(true)
  }
  const onPointerMove = (event) => {
    const drag = dragRef.current
    if (!drag) return
    setOffset({ x: drag.ox + (event.clientX - drag.x), y: drag.oy + (event.clientY - drag.y) })
  }
  const onPointerUp = (event) => {
    if (dragRef.current) {
      dragRef.current = null
      setDragging(false)
      event.currentTarget.releasePointerCapture?.(event.pointerId)
    }
  }

  return (
    <div className="image-viewer" role="dialog" aria-modal="true" aria-label={image.name || 'Image preview'}>
      <div className="image-viewer-backdrop" onClick={onClose} />
      <div className="image-viewer-bar">
        <span className="image-viewer-name" title={image.name}>{image.name || 'Image preview'}</span>
        <div className="image-viewer-controls">
          <button type="button" className="viewer-btn" aria-label="Zoom out" onClick={() => zoomBy(0.8)}>−</button>
          <button type="button" className="viewer-zoom" title="Reset zoom" onClick={reset}>{Math.round(scale * 100)}%</button>
          <button type="button" className="viewer-btn" aria-label="Zoom in" onClick={() => zoomBy(1.25)}>＋</button>
          <span className="viewer-sep" aria-hidden="true" />
          <button type="button" className="viewer-btn" aria-label="Download image" title="Download" onClick={download}>⤓</button>
          <button type="button" className="viewer-btn" aria-label="Close preview" title="Close (Esc)" onClick={onClose}>✕</button>
        </div>
      </div>
      <div
        ref={stageRef}
        className={'image-viewer-stage' + (dragging ? ' dragging' : '') + (scale > 1 ? ' pannable' : '')}
        onDoubleClick={() => (scale === 1 ? setScale(2) : reset())}
        onPointerDown={onPointerDown}
        onPointerMove={onPointerMove}
        onPointerUp={onPointerUp}
        onPointerCancel={onPointerUp}
      >
        <img
          className="image-viewer-img"
          src={image.src}
          alt={image.name || 'Preview'}
          draggable={false}
          style={{ transform: `translate(${offset.x}px, ${offset.y}px) scale(${scale})` }}
        />
      </div>
      <div className="image-viewer-hint">Scroll to zoom · drag to pan · double-click to fit</div>
    </div>
  )
}
