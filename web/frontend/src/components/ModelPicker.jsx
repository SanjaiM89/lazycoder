'use client'

import { useEffect, useMemo, useRef, useState } from 'react'

// Model picker matching the LazyCoder desktop app (Composer::showModelPopover):
// a 38px provider rail on the left, a searchable grouped model list in the
// middle (rows with provider glyph, "current", ∞ for house models and
// Ctrl+N hints), and the REASONING effort pane on the right. Clicking a
// model selects it and keeps the picker open; choosing an effort closes it.
const RAIL = [
  { id: 'all', label: 'All providers', glyph: '▦' },
  { id: 'house', label: 'LazyCoder Models', glyph: '◆' },
  { id: 'endpoint', label: 'Custom Endpoint', glyph: '⌘' },
  { id: 'opencode', label: 'OpenCode', glyph: '◇' },
  { id: 'antigravity', label: 'Antigravity', glyph: '△' },
]

function glyphFor(groupId) {
  if (groupId === 'house') return '◆'
  if (groupId === 'opencode') return '◇'
  if (groupId === 'antigravity') return '△'
  return '⌘'
}

export default function ModelPicker({
  groups, selectedKey, onSelect, effort, onEffort, onOpenSettings, onClose,
}) {
  const [filter, setFilter] = useState('all')
  const [query, setQuery] = useState('')
  const [highlight, setHighlight] = useState(selectedKey)
  const searchRef = useRef(null)

  useEffect(() => { searchRef.current?.focus() }, [])
  useEffect(() => { setHighlight(selectedKey) }, [selectedKey])

  const visibleGroups = useMemo(() => groups.map((group) => ({
    ...group,
    items: group.items.filter((item) => !query
      || (group.id + ':' + item.id + ' ' + item.label).toLowerCase().includes(query.toLowerCase())),
  })).filter((group) => filter === 'all' || group.id === filter), [groups, filter, query])

  const flatKeys = useMemo(() => {
    const keys = []
    for (const group of visibleGroups)
      for (const item of group.items) keys.push(group.id + ':' + item.id)
    return keys
  }, [visibleGroups])

  useEffect(() => {
    const onKey = (event) => {
      if (event.key === 'Escape') { onClose(); return }
      if ((event.ctrlKey || event.metaKey) && /^[1-9]$/.test(event.key)) {
        const key = flatKeys[Number(event.key) - 1]
        if (key) { onSelect(key); event.preventDefault() }
        return
      }
      if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
        const index = flatKeys.indexOf(highlight)
        const next = flatKeys[Math.max(0, Math.min(flatKeys.length - 1,
          index + (event.key === 'ArrowDown' ? 1 : -1)))]
        if (next) setHighlight(next)
        event.preventDefault()
      }
      if (event.key === 'Enter' && highlight && document.activeElement === searchRef.current) {
        onSelect(highlight)
        event.preventDefault()
      }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [flatKeys, highlight, onClose, onSelect])

  const highlighted = useMemo(() => {
    const [group, ...rest] = (highlight || '').split(':')
    const id = rest.join(':')
    for (const entry of groups) {
      if (entry.id !== group) continue
      return entry.items.find((item) => item.id === id) || null
    }
    return null
  }, [highlight, groups])

  const levels = ['auto', ...(highlighted?.efforts?.length ? highlighted.efforts : ['low', 'medium', 'high'])]
  let rowIndex = 0

  return (
    <>
      <div className="picker-scrim" onClick={onClose} />
      <div className="picker" role="dialog" aria-label="Select model">
        <div className="picker-body">
          <div className="picker-rail">
            {RAIL.map((entry) => (
              <button key={entry.id} type="button" title={entry.label}
                className={'rail-btn' + (entry.id === filter ? ' active' : '')}
                onClick={() => setFilter(entry.id)}>{entry.glyph}</button>
            ))}
          </div>

          <div className="picker-main">
            <div className="picker-searchrow">
              <span className="picker-searchicon">⌕</span>
              <input ref={searchRef} className="picker-search" placeholder="Search models…"
                value={query} onChange={(event) => setQuery(event.target.value)} />
            </div>
            <div className="picker-list">
              {visibleGroups.map((group) => (
                <div key={group.id}>
                  <div className="picker-group">
                    <span>{group.label.toUpperCase()}</span>
                    {group.note && <span className="picker-note">{group.note}</span>}
                  </div>
                  {group.items.length === 0 && group.id === 'endpoint' && !query && (
                    <button type="button" className="picker-add-endpoint"
                      onClick={() => onOpenSettings?.('models')}>
                      <span>＋</span> Add Endpoint
                    </button>
                  )}
                  {group.items.length === 0 && group.note && !query && group.id !== 'endpoint' && (
                    <div className="picker-group-note">{group.note}</div>
                  )}
                  {group.items.map((item) => {
                    const key = group.id + ':' + item.id
                    const index = rowIndex++
                    return (
                      <button key={key} type="button"
                        className={'picker-row'
                          + (key === highlight ? ' highlighted' : '')
                          + (key === selectedKey ? ' selected' : '')}
                        onMouseEnter={() => setHighlight(key)}
                        onClick={() => onSelect(key)}>
                        <span className={'row-glyph grp-' + group.id}>{glyphFor(group.id)}</span>
                        <span className="row-label">{item.label}</span>
                        {item.current && <span className="row-current">current</span>}
                        {item.unlimited && <span className="row-inf">∞</span>}
                        {item.meta && <span className="row-meta">{item.meta}</span>}
                        {index < 9 && <span className="row-ctrl">Ctrl+{index + 1}</span>}
                      </button>
                    )
                  })}
                </div>
              ))}
              {flatKeys.length === 0 && !(filter === 'endpoint' && !query) && (
                <div className="picker-empty">No matching models</div>
              )}
            </div>
          </div>

          <div className="picker-reasoning">
            <div className="reasoning-title">REASONING</div>
            <div className="reasoning-model">{highlighted?.label || 'Auto'}</div>
            <div className="reasoning-list">
              {levels.map((level) => (
                <button key={level} type="button"
                  className={'reasoning-row' + (effort === level ? ' active' : '')}
                  onClick={() => onEffort(level)}>
                  <span>{level === 'auto' ? 'Auto' : level.charAt(0).toUpperCase() + level.slice(1)}</span>
                  {level === 'auto' && <span className="reasoning-default">Default</span>}
                </button>
              ))}
            </div>
            <p className="reasoning-hint">
              Sent as <code>reasoning_effort</code> when the model supports it.
            </p>
            <div className="reasoning-note-line" />
            <p className="reasoning-note">
              Endpoint, OpenCode and Antigravity are all available as engines.
            </p>
          </div>
        </div>

        <div className="picker-foot">
          <span className="picker-access"><span aria-hidden="true">⛨</span> Access from the composer</span>
          <span style={{ flex: 1 }} />
          <button type="button" className="picker-manage"
            onClick={() => onOpenSettings?.('models')}>
            <span aria-hidden="true">☰</span> Model settings
          </button>
        </div>
      </div>
    </>
  )
}
