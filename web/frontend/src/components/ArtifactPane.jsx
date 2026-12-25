'use client'

import { useEffect, useMemo, useState } from 'react'
import {
  documentBlob, downloadDocument, downloadText, fileBlob, fileUrl, triggerDownload,
} from '../lib/api'
import Markdown from './Markdown'

// Right-hand artifacts pane. Two shapes:
//  - real files generated in the workspace: { fileId, name, mime, kind }
//    (PDF, XLSX, DOCX, PPTX, CSV, JSON, markdown, text, HTML, images, video, audio)
//    -> preview inline, download, share (native share / email / copy link)
//  - editable JSON documents: { kind, title, doc } with Preview / Edit tabs.
function clone(value) { return JSON.parse(JSON.stringify(value)) }

function tableOf(doc, sheetIndex) {
  const sheets = doc.sheets && doc.sheets.length ? doc.sheets : [doc.table || { headers: [], rows: [] }]
  return sheets[Math.min(sheetIndex, sheets.length - 1)] || { headers: [], rows: [] }
}

function withTable(doc, sheetIndex, table) {
  const next = clone(doc)
  if (next.sheets && next.sheets.length) {
    next.sheets[sheetIndex] = { ...next.sheets[sheetIndex], ...table }
  } else {
    next.table = table
  }
  return next
}

function previewHtml(doc) {
  if (doc.kind === 'html' && doc.sections === undefined && doc.html) return doc.html
  const title = doc.title || 'Document'
  const sectionHtml = (doc.sections || []).map((section) =>
    `<h2>${escapeHtml(section.heading || '')}</h2><div>${escapeHtml(section.body || '').replace(/\n/g, '<br>')}</div>`).join('')
  const tables = []
  const pushTable = (table) => {
    if (!table || (!table.headers?.length && !table.rows?.length)) return
    let html = '<table>'
    if (table.headers?.length) html += `<tr>${table.headers.map((h) => `<th>${escapeHtml(cell(h))}</th>`).join('')}</tr>`
    for (const row of table.rows || [])
      html += `<tr>${row.map((c) => `<td>${escapeHtml(cell(c))}</td>`).join('')}</tr>`
    tables.push(`${html}</table>`)
  }
  pushTable(doc.table)
  for (const sheet of doc.sheets || []) pushTable(sheet)
  return `<!DOCTYPE html><html><head><meta charset="utf-8"><style>
    body{font-family:system-ui,sans-serif;margin:28px;color:#222;line-height:1.5}
    table{border-collapse:collapse;margin:12px 0}td,th{border:1px solid #bbb;padding:6px 10px;text-align:left}
    th{background:#f0eefc}</style></head><body><h1>${escapeHtml(title)}</h1>${sectionHtml}${tables.join('')}</body></html>`
}

function escapeHtml(text) {
  return String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
}
function cell(value) {
  return Array.isArray(value) ? value.join(' ') : String(value ?? '')
}

function blobToBase64(blob) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader()
    reader.onload = () => {
      const result = String(reader.result || '')
      resolve(result.includes(',') ? result.slice(result.indexOf(',') + 1) : result)
    }
    reader.onerror = reject
    reader.readAsDataURL(blob)
  })
}

function csvToTable(text) {
  const lines = String(text || '').trim().split(/\r?\n/).filter(Boolean)
  if (!lines.length) return null
  const split = (line) => line.split(',').map((part) => part.trim().replace(/^"|"$/g, ''))
  return { headers: split(lines[0]), rows: lines.slice(1).map(split) }
}

function prettyJson(text) {
  try { return JSON.stringify(JSON.parse(text), null, 2) } catch { return text }
}

export default function ArtifactPane({ artifact, onClose, onPersist, onOpenImage }) {
  const isFile = !!artifact.fileId
  const [versions, setVersions] = useState(() => (artifact.doc ? [clone(artifact.doc)] : []))
  const [tab, setTab] = useState('preview')
  const [sheetIndex, setSheetIndex] = useState(0)
  const [fileSheetIndex, setFileSheetIndex] = useState(0)
  const [slideIndex, setSlideIndex] = useState(0)
  const [error, setError] = useState('')
  const [mediaUrl, setMediaUrl] = useState('')
  const [textPreview, setTextPreview] = useState('')
  const [parsed, setParsed] = useState(null)
  const [shareOpen, setShareOpen] = useState(false)
  const [shareMsg, setShareMsg] = useState('')

  const doc = isFile ? null : versions[versions.length - 1]
  const kind = String((isFile ? artifact.kind : doc?.kind) || 'file').toLowerCase()
  const title = isFile ? (artifact.title || artifact.name || 'File') : (doc?.title || '')
  const fileName = isFile ? (artifact.name || title || 'file') : `${title || 'artifact'}.${kind === 'doc' ? 'pdf' : kind}`
  const version = versions.length
  const isSpreadsheet = !isFile && (kind === 'xlsx' || kind === 'csv')
  const sheets = doc?.sheets && doc.sheets.length ? doc.sheets : null
  const table = useMemo(() => (doc ? tableOf(doc, sheetIndex) : { headers: [], rows: [] }), [doc, sheetIndex])

  // Real file artifacts: load blob URL + parsed/text preview.
  useEffect(() => {
    if (!isFile) return undefined
    let cancelled = false
    let url = ''
    setError('')
    setFileSheetIndex(0)
    setSlideIndex(0)
    setMediaUrl('')
    setTextPreview('')
    setParsed(null)
    ;(async () => {
      try {
        const blob = await fileBlob(artifact.fileId)
        if (cancelled) return
        url = URL.createObjectURL(blob)
        setMediaUrl(url)
        if (['json', 'md', 'txt', 'html'].includes(kind)) {
          setTextPreview(await blob.text())
        } else if (['xlsx', 'docx', 'pptx', 'csv'].includes(kind)) {
          const dataBase64 = await blobToBase64(blob)
          const response = await fetch('/api/documents/parse', {
            method: 'POST', headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ name: fileName, dataBase64 }),
          })
          if (response.ok) {
            const result = await response.json()
            if (!cancelled) setParsed(result)
          } else if (kind === 'csv') {
            setTextPreview(await blob.text())
          }
        }
      } catch (err) {
        if (!cancelled) setError(err.message || 'Could not load the file')
      }
    })()
    return () => {
      cancelled = true
      if (url) URL.revokeObjectURL(url)
    }
  }, [isFile, artifact.fileId, kind, fileName])

  // JSON-doc PDF artifacts: render the real PDF and preview it inline.
  useEffect(() => {
    if (isFile || !doc || kind !== 'pdf') return undefined
    let cancelled = false
    let url = ''
    documentBlob(doc).then((blob) => {
      if (cancelled) return
      url = URL.createObjectURL(blob)
      setMediaUrl(url)
    }).catch((err) => { if (!cancelled) setError(err.message || 'Could not render the PDF') })
    return () => {
      cancelled = true
      if (url) URL.revokeObjectURL(url)
    }
  }, [isFile, doc, kind])

  const saveVersion = (nextDoc) => {
    setVersions((current) => [...current, clone(nextDoc)])
    setError('')
    onPersist?.(clone(nextDoc))
  }

  const download = async () => {
    setError('')
    try {
      if (isFile) triggerDownload(await fileBlob(artifact.fileId), fileName)
      else await downloadDocument(doc, 'document')
    } catch (err) {
      setError(err.message)
    }
  }

  const artifactBlob = async () => {
    if (isFile) return fileBlob(artifact.fileId)
    return documentBlob(doc)
  }

  const shareNative = async () => {
    setShareMsg('')
    try {
      const blob = await artifactBlob()
      const file = new File([blob], fileName, { type: blob.type || artifact.mime || 'application/octet-stream' })
      if (navigator.canShare?.({ files: [file] })) {
        await navigator.share({ files: [file], title, text: title })
        return
      }
      const url = isFile ? window.location.origin + fileUrl(artifact.fileId, true) : undefined
      if (navigator.share) {
        await navigator.share({ title, text: `LazyCoder artifact: ${fileName}`, ...(url ? { url } : {}) })
        return
      }
      setShareMsg('Sharing is not supported here. Use Email or Copy link instead.')
      setShareOpen(true)
    } catch (err) {
      if (err?.name !== 'AbortError') setShareMsg(err.message || 'Share failed')
    }
  }

  const shareEmail = () => {
    const subject = encodeURIComponent(`LazyCoder file: ${fileName}`)
    let body
    if (isFile) {
      const link = window.location.origin + fileUrl(artifact.fileId, true)
      body = encodeURIComponent(`Hi,\n\nHere is the file "${fileName}" from LazyCoder.\nDownload link: ${link}\n`)
    } else {
      body = encodeURIComponent(`Hi,\n\nThe file "${fileName}" from LazyCoder is attached (download it first in the app).\n`)
    }
    window.location.href = `mailto:?subject=${subject}&body=${body}`
  }

  const copyShareLink = async () => {
    setShareMsg('')
    if (!isFile) {
      setShareMsg('This draft is not saved as a file. Download it first, then share the file.')
      return
    }
    try {
      await navigator.clipboard.writeText(window.location.origin + fileUrl(artifact.fileId, true))
      setShareMsg('Download link copied.')
    } catch {
      setShareMsg('Clipboard is not available.')
    }
  }

  const setCell = (rowIndex, colIndex, value) => {
    const next = clone(table)
    next.headers = next.headers || []
    next.rows = next.rows || []
    if (rowIndex < 0) {
      while (next.headers.length <= colIndex) next.headers.push('')
      next.headers[colIndex] = value
    } else {
      while (next.rows.length <= rowIndex) next.rows.push([])
      while (next.rows[rowIndex].length <= colIndex) next.rows[rowIndex].push('')
      next.rows[rowIndex][colIndex] = value
    }
    saveVersion(withTable(doc, sheetIndex, next))
  }

  const setSection = (index, field, value) => {
    const next = clone(doc)
    next.sections = next.sections || []
    next.sections[index] = { ...(next.sections[index] || {}), [field]: value }
    saveVersion(next)
  }

  const setTitle = (value) => saveVersion({ ...clone(doc), title: value })

  const renderTable = (sheetTable, name) => (
    <div className="artifact-tablewrap" key={name}>
      <table className="artifact-table">
        <thead>
          <tr>{(sheetTable.headers || []).map((header, ci) => <th key={ci}>{cell(header)}</th>)}</tr>
        </thead>
        <tbody>
          {(sheetTable.rows || []).map((row, ri) => (
            <tr key={ri}>{row.map((value, ci) => <td key={ci}>{cell(value)}</td>)}</tr>
          ))}
        </tbody>
      </table>
    </div>
  )

  const alignOf = (value) => ({
    l: 'left', left: 'left', ctr: 'center', center: 'center', r: 'right', right: 'right', just: 'justify', justify: 'justify',
  }[value] || undefined)

  const renderRuns = (runs, fallback) => {
    if (!runs?.length) return fallback || ''
    return runs.map((run, index) => {
      const style = {}
      if (run.bold) style.fontWeight = 700
      if (run.italic) style.fontStyle = 'italic'
      if (run.underline) style.textDecoration = 'underline'
      if (run.size) style.fontSize = `${Math.max(8, Math.min(72, run.size))}px`
      if (run.color && /^[0-9a-f]{6}$/i.test(run.color)) style.color = `#${run.color}`
      return <span key={index} style={style}>{run.text}</span>
    })
  }

  const renderDocx = () => {
    const blocks = parsed?.blocks || []
    if (!blocks.length) {
      return parsed?.text
        ? <pre className="artifact-text">{parsed.text}</pre>
        : <p className="muted">No text found in this document.</p>
    }
    return (
      <div className="docx-viewer">
        <div className="docx-page">
          {blocks.map((block, index) => {
            if (block.type === 'table') {
              return (
                <table key={index} className="docx-table">
                  <tbody>
                    {(block.rows || []).map((row, ri) => (
                      <tr key={ri}>{row.map((value, ci) => (
                        <td key={ci}>{value}</td>
                      ))}</tr>
                    ))}
                  </tbody>
                </table>
              )
            }
            if (block.type === 'image') {
              return <img key={index} className="docx-image" src={block.src} alt="" />
            }
            const styleName = String(block.style || '').toLowerCase()
            let Tag = 'p'
            let cls = 'docx-p'
            if (styleName.includes('title')) { Tag = 'h1'; cls = 'docx-title' }
            else if (styleName.includes('subtitle')) { Tag = 'p'; cls = 'docx-subtitle' }
            else {
              const match = styleName.match(/heading\s*([1-6])/)
              if (match) { Tag = `h${match[1]}`; cls = `docx-heading docx-h${match[1]}` }
            }
            return (
              <Tag key={index} className={cls} style={{ textAlign: alignOf(block.align) }}>
                {renderRuns(block.runs, block.text)}
              </Tag>
            )
          })}
        </div>
      </div>
    )
  }

  const colLetter = (index) => {
    let name = ''
    let n = index
    do { name = String.fromCharCode(65 + (n % 26)) + name; n = Math.floor(n / 26) - 1 } while (n >= 0)
    return name
  }

  const renderSheetGrid = (sheetTable) => {
    const headers = sheetTable?.headers || []
    const rows = sheetTable?.rows || []
    const allRows = [headers, ...rows]
    const cols = Math.max(headers.length, ...rows.map((row) => row.length), 0)
    if (!cols) return <p className="muted">This sheet is empty.</p>
    return (
      <div className="sheet-viewer">
        <div className="sheet-scroll">
          <table className="sheet-grid">
            <thead>
              <tr>
                <th className="sheet-corner" />
                {Array.from({ length: cols }).map((_, ci) => <th key={ci}>{colLetter(ci)}</th>)}
              </tr>
            </thead>
            <tbody>
              {allRows.map((row, ri) => (
                <tr key={ri}>
                  <th className="sheet-rownum">{ri + 1}</th>
                  {Array.from({ length: cols }).map((_, ci) => {
                    const value = row?.[ci] ?? ''
                    const text = cell(value)
                    const numeric = ri > 0 && text.trim() !== '' && !Number.isNaN(Number(text.replace(/,/g, '')))
                    return (
                      <td key={ci} className={ri === 0 ? 'sheet-headcell' : ''}
                        style={{ textAlign: numeric ? 'right' : 'left' }}>{text}</td>
                    )
                  })}
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </div>
    )
  }

  const renderXlsx = () => {
    const sheets = parsed?.sheets || []
    if (!sheets.length) return <p className="muted">No sheets found in this workbook.</p>
    const active = Math.min(fileSheetIndex, sheets.length - 1)
    return (
      <div className="xlsx-viewer">
        <div className="sheet-tabs" role="tablist">
          {sheets.map((sheet, index) => (
            <button key={index} type="button" role="tab" aria-selected={index === active}
              className={'sheet-tab' + (index === active ? ' active' : '')}
              onClick={() => setFileSheetIndex(index)}>{sheet.name || `Sheet${index + 1}`}</button>
          ))}
        </div>
        {renderSheetGrid(sheets[active])}
      </div>
    )
  }

  const renderPptx = () => {
    const slides = parsed?.slides || []
    if (!slides.length) return <p className="muted">No slides found in this presentation.</p>
    const slideW = parsed.slideWidth || 12192000
    const slideH = parsed.slideHeight || 6858000
    const slideWpt = slideW / 12700
    const active = Math.min(slideIndex, slides.length - 1)
    const elements = slides[active]?.elements || []
    return (
      <div className="pptx-viewer">
        <div className="pptx-stage" style={{ aspectRatio: `${slideW} / ${slideH}` }}>
          {elements.map((el, index) => {
            const pos = {
              left: `${((el.x || 0) / slideW) * 100}%`,
              top: `${((el.y || 0) / slideH) * 100}%`,
              width: `${((el.w || 0) / slideW) * 100}%`,
              height: `${((el.h || 0) / slideH) * 100}%`,
            }
            if (el.type === 'image') {
              return <img key={index} className="pptx-image" src={el.src} alt="" style={pos} />
            }
            if (el.type === 'table') {
              return (
                <div key={index} className="pptx-tablewrap" style={pos}>
                  <table className="pptx-table">
                    <tbody>
                      {(el.rows || []).map((row, ri) => (
                        <tr key={ri}>{row.map((value, ci) => <td key={ci}>{value}</td>)}</tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              )
            }
            const isHeadline = el.y < slideH * 0.3 && el.h < slideH * 0.35
            return (
              <div key={index} className={'pptx-text' + (isHeadline ? ' headline' : '')} style={pos}>
                {(el.paragraphs || []).map((paragraph, pi) => (
                  <p key={pi} style={{ textAlign: alignOf(paragraph.align) }}>
                    {(paragraph.runs || []).map((run, ri) => {
                      const style = {}
                      if (run.size) style.fontSize = `${Math.max(1.4, (run.size / slideWpt) * 100)}cqw`
                      if (run.bold) style.fontWeight = 700
                      if (run.italic) style.fontStyle = 'italic'
                      if (run.underline) style.textDecoration = 'underline'
                      if (run.color && /^[0-9a-f]{6}$/i.test(run.color)) style.color = `#${run.color}`
                      return <span key={ri} style={style}>{run.text}</span>
                    })}
                  </p>
                ))}
              </div>
            )
          })}
        </div>
        <div className="pptx-nav">
          <button type="button" className="chip" disabled={active <= 0}
            onClick={() => setSlideIndex(Math.max(0, active - 1))}>← Prev</button>
          <span className="pptx-count">Slide {active + 1} / {slides.length}</span>
          <button type="button" className="chip" disabled={active >= slides.length - 1}
            onClick={() => setSlideIndex(Math.min(slides.length - 1, active + 1))}>Next →</button>
        </div>
      </div>
    )
  }

  const renderFilePreview = () => {
    if (kind === 'pdf') {
      return mediaUrl
        ? <iframe title={fileName} className="artifact-frame" src={mediaUrl} />
        : <p className="muted">Loading PDF…</p>
    }
    if (kind === 'image') {
      return mediaUrl ? (
        <button type="button" className="artifact-image-open"
          title="Open full-screen preview"
          onClick={() => onOpenImage?.({ name: fileName, src: mediaUrl })}>
          <img className="artifact-media" src={mediaUrl} alt={fileName} />
          <span className="artifact-image-hint">Click to preview</span>
        </button>
      ) : <p className="muted">Loading image…</p>
    }
    if (kind === 'video') {
      return mediaUrl ? <video className="artifact-media" controls src={mediaUrl} /> : <p className="muted">Loading video…</p>
    }
    if (kind === 'audio') {
      return mediaUrl ? <audio className="artifact-audio" controls src={mediaUrl} /> : <p className="muted">Loading audio…</p>
    }
    if (kind === 'html') {
      return mediaUrl
        ? <iframe title={fileName} className="artifact-frame" sandbox="allow-scripts" src={mediaUrl} />
        : <p className="muted">Loading preview…</p>
    }
    if (kind === 'json') {
      return <pre className="artifact-text">{textPreview ? prettyJson(textPreview) : 'Loading…'}</pre>
    }
    if (kind === 'md') {
      return <div className="artifact-preview-doc"><Markdown text={textPreview} /></div>
    }
    if (kind === 'txt') {
      return <pre className="artifact-text">{textPreview || 'Loading…'}</pre>
    }
    if (kind === 'csv') {
      if (parsed?.table) return renderTable(parsed.table, 'csv')
      const tableData = csvToTable(textPreview)
      return tableData ? renderTable(tableData, 'csv') : <p className="muted">Loading CSV…</p>
    }
    if (kind === 'docx') {
      if (!parsed) return <p className="muted">Loading preview…</p>
      return parsed.error ? <p className="muted">{parsed.error}</p> : renderDocx()
    }
    if (kind === 'xlsx') {
      if (!parsed) return <p className="muted">Loading preview…</p>
      return parsed.error ? <p className="muted">{parsed.error}</p> : renderXlsx()
    }
    if (kind === 'pptx') {
      if (!parsed) return <p className="muted">Loading preview…</p>
      return parsed.error ? <p className="muted">{parsed.error}</p> : renderPptx()
    }
    return (
      <div className="artifact-unsupported">
        <p className="muted">No inline preview for .{kind} files.</p>
        <button type="button" className="btn-primary small" onClick={download}>Download {fileName}</button>
      </div>
    )
  }

  const renderDocPreview = () => {
    if (kind === 'pdf') {
      return mediaUrl
        ? <iframe key={version} title={title || 'PDF preview'} className="artifact-frame" src={mediaUrl} />
        : <p className="muted">Rendering PDF…</p>
    }
    if (kind === 'json') {
      return <pre className="artifact-text">{prettyJson(JSON.stringify(doc, null, 2))}</pre>
    }
    if (kind === 'html') {
      return (
        <iframe key={version} title={doc.title || 'Artifact preview'} className="artifact-frame"
          sandbox="allow-scripts" srcDoc={previewHtml(doc)} />
      )
    }
    if (kind === 'image' && (doc.dataUrl || doc.url || doc.src)) {
      const imageSrc = doc.dataUrl || doc.url || doc.src
      return (
        <button type="button" className="artifact-image-open"
          title="Open full-screen preview"
          onClick={() => onOpenImage?.({ name: doc.title || 'Image', src: imageSrc })}>
          <img className="artifact-media" src={imageSrc} alt={doc.title || 'image'} />
          <span className="artifact-image-hint">Click to preview</span>
        </button>
      )
    }
    if (kind === 'video' && (doc.url || doc.src)) {
      return <video className="artifact-media" controls src={doc.url || doc.src} />
    }
    if (isSpreadsheet) {
      return (
        <div className="artifact-tablewrap">
          {sheets && sheets.length > 1 && (
            <div className="artifact-sheets">
              {sheets.map((sheet, index) => (
                <button key={index} type="button" className={'chip' + (index === sheetIndex ? ' primary' : '')}
                  onClick={() => setSheetIndex(index)}>{sheet.name || `Sheet${index + 1}`}</button>
              ))}
            </div>
          )}
          {renderTable(table, 'doc-table')}
          {(!table.headers?.length && !table.rows?.length) && <p className="muted">Empty spreadsheet — switch to Edit to add data.</p>}
        </div>
      )
    }
    return (
      <div className="artifact-preview-doc">
        <h1>{doc.title}</h1>
        {(doc.sections || []).map((section, index) => (
          <div key={index}>
            {section.heading && <h2>{section.heading}</h2>}
            <Markdown text={section.body || ''} />
          </div>
        ))}
        {doc.table && renderTable(doc.table, 'doc-inline-table')}
        {!doc.sections?.length && !doc.table && <p className="muted">Nothing to preview yet.</p>}
      </div>
    )
  }

  return (
    <section className="artifact-pane" aria-label="Artifact">
      <header className="artifact-head">
        <div className="artifact-titlewrap">
          <span className="artifact-kind">{kind.toUpperCase()}</span>
          {isFile ? (
            <span className="artifact-filetitle" title={fileName}>{title}</span>
          ) : (
            <input className="artifact-title" value={doc.title || ''} aria-label="Artifact title"
              onChange={(event) => setTitle(event.target.value)} />
          )}
          {!isFile && <span className="artifact-version">v{version}</span>}
        </div>
        <div className="artifact-actions">
          {!isFile && (
            <div className="artifact-tabs" role="tablist">
              <button type="button" role="tab" aria-selected={tab === 'preview'}
                className={tab === 'preview' ? 'active' : ''} onClick={() => setTab('preview')}>Preview</button>
              <button type="button" role="tab" aria-selected={tab === 'edit'}
                className={tab === 'edit' ? 'active' : ''} onClick={() => setTab('edit')}>Edit</button>
            </div>
          )}
          <button type="button" className="chip" onClick={() => { setShareOpen((v) => !v); setShareMsg(''); }}>
            Share
          </button>
          {!isFile && (
            <button type="button" className="chip" onClick={() => downloadText(JSON.stringify(doc, null, 2), `${doc.title || 'artifact'}.artifact.json`, 'application/json')}>
              Copy JSON
            </button>
          )}
          <button type="button" className="btn-primary small" onClick={download}>
            Download {isFile ? (fileName.includes('.') ? `.${fileName.split('.').pop()}` : kind) : `.${kind}`}
          </button>
          <button type="button" className="icon-btn" onClick={onClose} aria-label="Close artifact pane">✕</button>
        </div>
      </header>

      {shareOpen && (
        <div className="artifact-share">
          <button type="button" className="chip" onClick={shareNative}>Share…</button>
          <button type="button" className="chip" onClick={shareEmail}>Email</button>
          <button type="button" className="chip" onClick={copyShareLink}>Copy link</button>
          {shareMsg && <span className="artifact-share-msg">{shareMsg}</span>}
        </div>
      )}

      {error && <div className="artifact-error">{error}</div>}
      {!isFile && versions.length > 1 && (
        <div className="artifact-versions">
          Versions:{versions.map((entry, index) => (
            <button key={index} type="button" className={'chip' + (index === versions.length - 1 ? ' primary' : '')}
              onClick={() => setVersions(versions.slice(0, index + 1))}>v{index + 1}</button>
          ))}
        </div>
      )}

      <div className="artifact-body">
        {isFile ? renderFilePreview() : tab === 'preview' ? renderDocPreview() : isSpreadsheet ? (
          <div className="artifact-editor">
            {sheets && sheets.length > 1 && (
              <div className="artifact-sheets">
                {sheets.map((sheet, index) => (
                  <button key={index} type="button" className={'chip' + (index === sheetIndex ? ' primary' : '')}
                    onClick={() => setSheetIndex(index)}>{sheet.name || `Sheet${index + 1}`}</button>
                ))}
              </div>
            )}
            <table className="artifact-table editing">
              <thead>
                <tr>
                  {(table.headers || []).map((header, ci) => (
                    <th key={ci}>
                      <input value={cell(header)} aria-label={`Header ${ci + 1}`}
                        onChange={(event) => setCell(-1, ci, event.target.value)} />
                    </th>
                  ))}
                  <th><button type="button" className="chip" onClick={() => {
                    const next = clone(table)
                    next.headers = [...(next.headers || []), '']
                    saveVersion(withTable(doc, sheetIndex, next))
                  }}>+ Col</button></th>
                </tr>
              </thead>
              <tbody>
                {(table.rows || []).map((row, ri) => (
                  <tr key={ri}>
                    {row.map((value, ci) => (
                      <td key={ci}>
                        <input value={cell(value)} aria-label={`Row ${ri + 1} column ${ci + 1}`}
                          onChange={(event) => setCell(ri, ci, event.target.value)} />
                      </td>
                    ))}
                  </tr>
                ))}
              </tbody>
            </table>
            <button type="button" className="chip" onClick={() => {
              const next = clone(table)
              const width = Math.max(1, (next.headers || []).length)
              next.rows = [...(next.rows || []), Array(width).fill('')]
              saveVersion(withTable(doc, sheetIndex, next))
            }}>+ Add row</button>
            <p className="muted small">Edits save as a new version. Download writes the edited file.</p>
          </div>
        ) : (
          <div className="artifact-editor">
            {(doc.sections || []).map((section, index) => (
              <div key={index} className="artifact-section-edit">
                <input className="input" value={section.heading || ''} placeholder="Heading"
                  aria-label={`Section ${index + 1} heading`}
                  onChange={(event) => setSection(index, 'heading', event.target.value)} />
                <textarea className="input" rows={5} value={section.body || ''} placeholder="Body text…"
                  aria-label={`Section ${index + 1} body`}
                  onChange={(event) => setSection(index, 'body', event.target.value)} />
                <button type="button" className="chip danger-chip" onClick={() => {
                  const next = clone(doc)
                  next.sections = next.sections.filter((_, i) => i !== index)
                  saveVersion(next)
                }}>Remove section</button>
              </div>
            ))}
            <button type="button" className="chip" onClick={() => {
              const next = clone(doc)
              next.sections = [...(next.sections || []), { heading: '', body: '' }]
              saveVersion(next)
            }}>+ Add section</button>
            <p className="muted small">Edits save as a new version. Download writes the edited file.</p>
          </div>
        )}
      </div>
    </section>
  )
}
