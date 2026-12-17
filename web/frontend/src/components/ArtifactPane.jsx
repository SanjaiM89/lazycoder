'use client'

import { useMemo, useState } from 'react'
import { downloadDocument, downloadText } from '../lib/api'
import Markdown from './Markdown'

// Claude-style artifacts pane: a right-hand panel with Preview/Edit tabs.
// Spreadsheets (xlsx/csv) edit as a table; documents (pdf/docx/md/txt/html)
// edit as sections; HTML artifacts preview in a sandboxed iframe. Saving an
// edit creates a new version; Download renders a real file via the backend.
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

export default function ArtifactPane({ artifact, onClose, onPersist }) {
  const [versions, setVersions] = useState(() => [clone(artifact.doc)])
  const [tab, setTab] = useState('preview')
  const [sheetIndex, setSheetIndex] = useState(0)
  const [error, setError] = useState('')
  const doc = versions[versions.length - 1]
  const version = versions.length
  const isSpreadsheet = doc.kind === 'xlsx' || doc.kind === 'csv'
  const isHtml = doc.kind === 'html'
  const sheets = doc.sheets && doc.sheets.length ? doc.sheets : null
  const table = useMemo(() => tableOf(doc, sheetIndex), [doc, sheetIndex])

  const saveVersion = (nextDoc) => {
    setVersions((current) => [...current, clone(nextDoc)])
    setError('')
    onPersist?.(clone(nextDoc))
  }

  const download = async () => {
    setError('')
    try {
      await downloadDocument(doc, 'document')
    } catch (err) {
      setError(err.message)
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

  return (
    <section className="artifact-pane" aria-label="Artifact">
      <header className="artifact-head">
        <div className="artifact-titlewrap">
          <span className="artifact-kind">{String(doc.kind || 'doc').toUpperCase()}</span>
          <input className="artifact-title" value={doc.title || ''} aria-label="Artifact title"
            onChange={(event) => setTitle(event.target.value)} />
          <span className="artifact-version">v{version}</span>
        </div>
        <div className="artifact-actions">
          <div className="artifact-tabs" role="tablist">
            <button type="button" role="tab" aria-selected={tab === 'preview'}
              className={tab === 'preview' ? 'active' : ''} onClick={() => setTab('preview')}>Preview</button>
            <button type="button" role="tab" aria-selected={tab === 'edit'}
              className={tab === 'edit' ? 'active' : ''} onClick={() => setTab('edit')}>Edit</button>
          </div>
          <button type="button" className="chip" onClick={() => downloadText(JSON.stringify(doc, null, 2), `${doc.title || 'artifact'}.artifact.json`, 'application/json')}>
            Copy JSON
          </button>
          <button type="button" className="btn-primary small" onClick={download}>Download .{doc.kind || 'pdf'}</button>
          <button type="button" className="icon-btn" onClick={onClose} aria-label="Close artifact pane">✕</button>
        </div>
      </header>

      {error && <div className="artifact-error">{error}</div>}
      {versions.length > 1 && (
        <div className="artifact-versions">
          Versions:{versions.map((entry, index) => (
            <button key={index} type="button" className={'chip' + (index === versions.length - 1 ? ' primary' : '')}
              onClick={() => setVersions(versions.slice(0, index + 1))}>v{index + 1}</button>
          ))}
        </div>
      )}

      <div className="artifact-body">
        {tab === 'preview' ? (
          isHtml ? (
            <iframe key={version} title={doc.title || 'Artifact preview'} className="artifact-frame"
              sandbox="allow-scripts" srcDoc={previewHtml(doc)} />
          ) : isSpreadsheet ? (
            <div className="artifact-tablewrap">
              {sheets && sheets.length > 1 && (
                <div className="artifact-sheets">
                  {sheets.map((sheet, index) => (
                    <button key={index} type="button" className={'chip' + (index === sheetIndex ? ' primary' : '')}
                      onClick={() => setSheetIndex(index)}>{sheet.name || `Sheet${index + 1}`}</button>
                  ))}
                </div>
              )}
              <table className="artifact-table">
                <thead>
                  <tr>{(table.headers || []).map((header, ci) => <th key={ci}>{cell(header)}</th>)}</tr>
                </thead>
                <tbody>
                  {(table.rows || []).map((row, ri) => (
                    <tr key={ri}>{row.map((value, ci) => <td key={ci}>{cell(value)}</td>)}</tr>
                  ))}
                </tbody>
              </table>
              {(!table.headers?.length && !table.rows?.length) && <p className="muted">Empty spreadsheet — switch to Edit to add data.</p>}
            </div>
          ) : (
            <div className="artifact-preview-doc">
              <h1>{doc.title}</h1>
              {(doc.sections || []).map((section, index) => (
                <div key={index}>
                  {section.heading && <h2>{section.heading}</h2>}
                  <Markdown text={section.body || ''} />
                </div>
              ))}
              {doc.table && (
                <table className="artifact-table">
                  <thead><tr>{(doc.table.headers || []).map((h, ci) => <th key={ci}>{cell(h)}</th>)}</tr></thead>
                  <tbody>{(doc.table.rows || []).map((row, ri) => (
                    <tr key={ri}>{row.map((value, ci) => <td key={ci}>{cell(value)}</td>)}</tr>
                  ))}</tbody>
                </table>
              )}
              {!doc.sections?.length && !doc.table && <p className="muted">Nothing to preview yet.</p>}
            </div>
          )
        ) : isSpreadsheet ? (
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
