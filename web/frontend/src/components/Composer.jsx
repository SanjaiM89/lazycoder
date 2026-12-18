'use client'

import { useEffect, useMemo, useRef, useState } from 'react'
import ModelPicker from './ModelPicker'

const COMMANDS = [
  { name: 'new', label: 'New chat', hint: 'Start a fresh conversation' },
  { name: 'settings', label: 'Settings', hint: 'Keys, skills, connectors, memory' },
  { name: 'export', label: 'Export chat', hint: 'Download this chat as Markdown' },
  { name: 'doc', label: 'Create a document', hint: 'Ask for a PDF/DOCX/MD file' },
  { name: 'sheet', label: 'Create a spreadsheet', hint: 'Ask for an XLSX/CSV file' },
]

function templateFor(intent) {
  if (intent === 'sheet')
    return 'Create a spreadsheet (.xlsx) titled "Budget" with a Sheet1 table of monthly income and expenses, honest example numbers in INR. '
  if (intent === 'doc')
    return 'Create a document titled "Report" (PDF via the artifact block) with sections: Summary, Details, and a small table. '
  return ''
}

export default function Composer({
  input, onInputChange, onSend, busy, onStop,
  modelLabel, effort, modelGroups, selectedModelKey, onSelectModel, onEffort,
  skills, selectedSkills, onToggleSkill,
  attachments, onAttachFiles, onRemoveAttachment,
  mcpCount, onOpenSettings, onNewChat, onExportChat, enterToSend, inputRef,
}) {
  const [pickerOpen, setPickerOpen] = useState(false)
  const [toolsOpen, setToolsOpen] = useState(false)
  const [pendingSkills, setPendingSkills] = useState([])
  const [uploading, setUploading] = useState(false)
  const [slashIndex, setSlashIndex] = useState(0)
  const fileRef = useRef(null)
  const localInputRef = useRef(null)
  const textareaRef = inputRef || localInputRef

  const slashQuery = useMemo(() => {
    if (!input.startsWith('/')) return null
    const token = input.slice(1).split(/\s/)[0]
    return token
  }, [input])

  const slashItems = useMemo(() => {
    if (slashQuery === null) return []
    const query = slashQuery.toLowerCase()
    const items = [
      ...skills.map((skill) => ({ type: 'skill', name: skill.name, label: skill.name, hint: skill.description || 'Skill' })),
      ...COMMANDS.map((command) => ({ type: 'command', ...command })),
    ]
    return items.filter((item) => !query || item.name.toLowerCase().includes(query))
  }, [slashQuery, skills])

  const slashOpen = slashQuery !== null && slashItems.length > 0 && !busy

  useEffect(() => { setSlashIndex(0) }, [slashQuery])

  const focusInput = () => textareaRef.current?.focus()

  const applySlashItem = (item) => {
    if (item.type === 'skill') {
      setPendingSkills((current) => (current.includes(item.name) ? current : [...current, item.name]))
      onToggleSkill?.(item.name, true)
      onInputChange('')
    } else if (item.name === 'new') {
      onInputChange('')
      onNewChat?.()
    } else if (item.name === 'settings') {
      onInputChange('')
      onOpenSettings?.('account')
    } else if (item.name === 'export') {
      onInputChange('')
      onExportChat?.()
    } else {
      onInputChange(templateFor(item.name))
    }
    focusInput()
  }

  const handleFiles = async (fileList) => {
    if (!fileList?.length) return
    setUploading(true)
    try { await onAttachFiles?.(Array.from(fileList)) } finally { setUploading(false) }
  }

  // Ctrl+V of a screenshot or copied image: clipboard items carry a File.
  const handlePaste = (event) => {
    const clipboard = event.clipboardData
    if (!clipboard) return
    const files = []
    const items = clipboard.items ? Array.from(clipboard.items) : []
    for (const item of items) {
      if (item.kind !== 'file') continue
      const file = item.getAsFile?.()
      if (file && (item.type.startsWith('image/') || (file.type || '').startsWith('image/'))) {
        files.push(file)
      }
    }
    if (!files.length) {
      const pasted = clipboard.files ? Array.from(clipboard.files) : []
      for (const file of pasted) {
        if ((file.type || '').startsWith('image/')) files.push(file)
      }
    }
    if (!files.length) return
    event.preventDefault()
    const stamp = Date.now()
    const named = files.map((file, index) => {
      const mime = file.type || 'image/png'
      const ext = mime.split('/')[1]?.replace('jpeg', 'jpg') || 'png'
      const generic = !file.name || /^image(\.\w+)?$/i.test(file.name)
      const name = generic ? `pasted-image-${stamp}-${index + 1}.${ext}` : file.name
      return new File([file], name, { type: mime })
    })
    handleFiles(named)
  }

  const submit = () => {
    const text = input.replace(/\/skill:[^\s]+/gi, '').trim()
    const skillNames = [...new Set([...pendingSkills, ...(selectedSkills || [])])]
    if (!text && skillNames.length === 0) return
    onSend(text, { skillNames })
    setPendingSkills([])
  }

  const onKeyDown = (event) => {
    if (slashOpen) {
      if (event.key === 'ArrowDown') {
        setSlashIndex((index) => Math.min(slashItems.length - 1, index + 1)); event.preventDefault(); return
      }
      if (event.key === 'ArrowUp') {
        setSlashIndex((index) => Math.max(0, index - 1)); event.preventDefault(); return
      }
      if (event.key === 'Enter' && !event.shiftKey) {
        event.preventDefault()
        applySlashItem(slashItems[slashIndex]); return
      }
      if (event.key === 'Escape') { onInputChange(''); return }
    }
    const wantsSend = enterToSend !== false
      ? event.key === 'Enter' && !event.shiftKey
      : event.key === 'Enter' && (event.ctrlKey || event.metaKey)
    if (wantsSend) { event.preventDefault(); submit() }
  }

  const autoGrow = (event) => {
    const element = event.target
    element.style.height = 'auto'
    element.style.height = Math.min(element.scrollHeight, 260) + 'px'
  }

  return (
    <div className="composer-wrap">
      <div className="composer" style={{ position: 'relative' }} onPaste={handlePaste}>
        {pickerOpen && (
          <ModelPicker
            groups={modelGroups}
            selectedKey={selectedModelKey}
            effort={effort}
            onSelect={(key) => onSelectModel?.(key)}
            onEffort={(level) => { onEffort?.(level); setPickerOpen(false) }}
            onOpenSettings={(section) => { setPickerOpen(false); onOpenSettings?.(section) }}
            onClose={() => setPickerOpen(false)}
          />
        )}

        {slashOpen && (
          <div className="slash-menu" role="listbox" aria-label="Slash commands">
            {slashItems.map((item, index) => (
              <button key={item.type + ':' + item.name} type="button" role="option"
                aria-selected={index === slashIndex}
                className={'slash-item' + (index === slashIndex ? ' active' : '')}
                onMouseEnter={() => setSlashIndex(index)}
                onClick={() => applySlashItem(item)}>
                <span className="slash-glyph">{item.type === 'skill' ? '✦' : '⌘'}</span>
                <span className="slash-label">/{item.name}</span>
                <span className="slash-hint">{item.hint}</span>
                <span className="slash-kind">{item.type === 'skill' ? 'skill' : 'command'}</span>
              </button>
            ))}
          </div>
        )}

        {toolsOpen && (
          <div className="tools-menu" role="menu">
            <button type="button" className="tools-item" onClick={() => { setToolsOpen(false); fileRef.current?.click() }}>
              <span>＋</span> Add files
              <span className="tools-hint">PDF, Excel, Word, CSV, text…</span>
            </button>
            <div className="tools-section-label">Skills {skills.length ? '' : '(none yet)'}</div>
            {skills.map((skill) => {
              const active = (selectedSkills || []).includes(skill.name) || pendingSkills.includes(skill.name)
              return (
                <button key={skill.name} type="button" className="tools-item"
                  onClick={() => onToggleSkill?.(skill.name, !active)}>
                  <span>{active ? '✓' : '✦'}</span> {skill.name}
                  <span className="tools-hint">{active ? 'on' : 'off'}</span>
                </button>
              )
            })}
            {skills.length === 0 && (
              <button type="button" className="tools-item muted-item"
                onClick={() => { setToolsOpen(false); onOpenSettings?.('skills') }}>
                <span>✦</span> Manage skills in Settings
              </button>
            )}
            <div className="menu-divider" />
            <button type="button" className="tools-item" onClick={() => { setToolsOpen(false); onInputChange(templateFor('sheet')); focusInput() }}>
              <span>▦</span> Create a spreadsheet
            </button>
            <button type="button" className="tools-item" onClick={() => { setToolsOpen(false); onInputChange(templateFor('doc')); focusInput() }}>
              <span>▤</span> Create a document
            </button>
            <div className="menu-divider" />
            <button type="button" className="tools-item" onClick={() => { setToolsOpen(false); onOpenSettings?.('connectors') }}>
              <span>⌘</span> Connectors / MCP
              <span className="tools-hint">{mcpCount ? `${mcpCount} server${mcpCount > 1 ? 's' : ''}` : 'none configured'}</span>
            </button>
          </div>
        )}

        {(attachments.length > 0 || pendingSkills.length > 0) && (
          <div className="composer-chips">
            {attachments.map((file, index) => {
              const isImage = file.kind === 'image' || (file.mime || '').startsWith('image/')
              if (isImage) {
                return (
                  <span key={file.id || index} className="attach-image" title={file.name}>
                    <span className="attach-image-frame">
                      {file.previewUrl
                        ? <img src={file.previewUrl} alt={file.name} />
                        : <span className="attach-image-fallback" aria-hidden="true">▣</span>}
                      <button type="button" className="attach-image-remove"
                        aria-label={`Remove ${file.name}`}
                        onClick={() => onRemoveAttachment?.(index)}>✕</button>
                    </span>
                    <span className="attach-image-name">{file.name}</span>
                  </span>
                )
              }
              return (
                <span key={file.id || index} className="attach-chip" title={file.text ? file.text.slice(0, 200) : file.name}>
                  <span aria-hidden="true">{file.kind === 'xlsx' || file.kind === 'csv' ? '▦' : file.kind === 'pdf' ? '▤' : '▣'}</span>
                  {file.name}
                  <button type="button" aria-label={`Remove ${file.name}`}
                    onClick={() => onRemoveAttachment?.(index)}>✕</button>
                </span>
              )
            })}
            {pendingSkills.map((name) => (
              <span key={name} className="attach-chip skill-chip">
                ✦ {name}
                <button type="button" aria-label={`Remove skill ${name}`}
                  onClick={() => setPendingSkills(pendingSkills.filter((entry) => entry !== name))}>✕</button>
              </span>
            ))}
            {uploading && <span className="attach-chip">Uploading…</span>}
          </div>
        )}

        <textarea ref={textareaRef} rows={1} value={input}
          placeholder="How can I help you today?"
          aria-label="Message LazyCoder"
          onChange={(event) => { onInputChange(event.target.value); autoGrow(event) }}
          onKeyDown={onKeyDown}
          onFocus={() => { setToolsOpen(false) }} />
        <input ref={fileRef} type="file" hidden multiple
          accept=".pdf,.xlsx,.xls,.docx,.csv,.tsv,.md,.txt,.json,.html,.htm,.png,.jpg,.jpeg,.webp,.gif,image/*"
          onChange={(event) => { handleFiles(event.target.files); event.target.value = '' }} />

        <div className="composer-row">
          <div className="left">
            <button type="button" className="round-btn" aria-label="Add files and tools"
              aria-haspopup="menu" aria-expanded={toolsOpen}
              onClick={() => { setToolsOpen((value) => !value); setPickerOpen(false) }}>＋</button>
            <button type="button" className="model-chip" onClick={() => { setPickerOpen((value) => !value); setToolsOpen(false) }}
              aria-haspopup="dialog" aria-expanded={pickerOpen}>
              <span className="model-chip-dot" aria-hidden="true" />
              <span className="model-chip-label">{modelLabel}{effort && effort !== 'auto' ? ` · ${effort}` : ''}</span>
              <span aria-hidden="true">▾</span>
            </button>
          </div>
          {busy ? (
            <button type="button" className="send" onClick={onStop} aria-label="Stop generating">■</button>
          ) : (
            <button type="button" className="send" onClick={submit}
              disabled={!input.trim() && pendingSkills.length === 0} aria-label="Send message">↑</button>
          )}
        </div>
      </div>
      <div className="hint">LazyCoder can make mistakes. Check important info. · Type <code>/</code> for skills &amp; commands · Shift+Enter for a new line</div>
    </div>
  )
}
