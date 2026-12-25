'use client'

import { useEffect, useState } from 'react'
import Markdown from './Markdown'
import LogoOrb from './LogoOrb'

// Desktop-faithful activity timeline: shimmering "Thinking" thought rows,
// compact tool rows with animated chevrons and expandable output, grouped
// "Exploring / Explored" runs, and a dedicated animated Web Search row.

const SHELL_NAMES = new Set(['run_command', 'shell', 'bash', 'terminal'])
const READ_NAMES = new Set(['read_file', 'read', 'list_files', 'list_directory', 'list', 'ls'])
const EDIT_NAMES = new Set([
  'write_file', 'write', 'write_to_file', 'edit_file', 'edit', 'multiedit',
  'patch', 'apply_patch', 'replace_file_content', 'multi_replace_file_content',
])
const SEARCH_NAMES = new Set([
  'grep', 'search_files', 'glob_files', 'glob',
  'web_search', 'websearch', 'webfetch', 'web_fetch',
])
const WEB_SEARCH_NAMES = new Set(['web_search', 'websearch'])
const WEB_FETCH_NAMES = new Set(['webfetch', 'web_fetch'])
const TOOL_TITLES = {
  run_command: 'Shell', shell: 'Shell', bash: 'Shell', terminal: 'Shell',
  read_file: 'Read', read: 'Read',
  list_files: 'List', list_directory: 'List', list: 'List', ls: 'List',
  glob_files: 'Glob', glob: 'Glob',
  grep: 'Grep', search_files: 'Grep',
  edit_file: 'Edit', edit: 'Edit', multiedit: 'Edit',
  replace_file_content: 'Edit', multi_replace_file_content: 'Edit',
  write_file: 'Write', write: 'Write', write_to_file: 'Write',
  patch: 'Patch', apply_patch: 'Patch',
  task: 'Task',
  webfetch: 'Webfetch', web_fetch: 'Webfetch',
  web_search: 'Web Search', websearch: 'Web Search',
}

function bareName(name) {
  return String(name || '').replace(/^lazy__/, '')
}
export function isWebSearchTool(name) {
  return WEB_SEARCH_NAMES.has(bareName(name))
}
export function isShellTool(name) {
  return SHELL_NAMES.has(bareName(name))
}
export function isEditTool(name) {
  return EDIT_NAMES.has(bareName(name))
}
function isReadTool(name) {
  return READ_NAMES.has(bareName(name))
}
function isSearchTool(name) {
  return SEARCH_NAMES.has(bareName(name))
}
export function toolTitle(name) {
  const bare = bareName(name)
  return TOOL_TITLES[bare] || bare || 'Tool'
}
function isGroupableTool(name) {
  const bare = bareName(name)
  if (WEB_SEARCH_NAMES.has(bare) || WEB_FETCH_NAMES.has(bare)) return false
  return isReadTool(name) || isSearchTool(name)
}
function isGroupableItem(item) {
  return item.type === 'reasoning' || (item.type === 'tool' && isGroupableTool(item.name))
}

function plural(count, one, many) {
  return `${count} ${count === 1 ? one : many}`
}

export function formatDurationShort(ms) {
  const total = Math.floor((Math.max(0, ms) + 500) / 1000)
  if (total >= 60) return `${Math.floor(total / 60)}m ${total % 60}s`
  return `${total}s`
}

function formatElapsed(ms) {
  const total = Math.floor(Math.max(0, ms) / 1000)
  if (total < 60) return `${total}s`
  return `${Math.floor(total / 60)}m ${total % 60}s`
}

// Last markdown heading (or **bold** standalone line) in reasoning, used as
// the desktop WorkingLine / Thought heading.
export function reasoningHeading(src) {
  const re = /^[ \t]*(?:#{1,6}[ \t]+(.+?)[ \t#]*|\*\*([^*\n]+)\*\*)[ \t]*\r?$/gm
  let last = ''
  let match
  while ((match = re.exec(String(src || '')))) last = match[1] || match[2] || ''
  return last.trim()
}

export function applyReasoningDelta(timeline, delta) {
  if (!delta) return timeline
  const last = timeline[timeline.length - 1]
  if (last && last.type === 'reasoning') {
    last.text = (last.text || '') + delta
  } else {
    timeline.push({
      type: 'reasoning',
      key: `reasoning-${timeline.length}`,
      text: delta,
      startedAt: Date.now(),
    })
  }
  return timeline
}

export function applyToolEvent(timeline, event) {
  const name = event.name || 'tool'
  const id = event.id || ''
  let index = id
    ? timeline.findIndex((item) => item.type === 'tool' && item.id === id)
    : -1
  if (index < 0) {
    index = timeline.findIndex((item) => item.type === 'tool'
      && item.name === name && item.status === 'running'
      && (!id || !item.id || item.id === id))
  }
  const payload = {
    id,
    name,
    status: event.status || 'completed',
    input: event.input != null ? String(event.input) : '',
    output: event.output != null ? String(event.output) : '',
  }
  if (index >= 0) {
    const previous = timeline[index]
    timeline[index] = {
      ...previous,
      ...payload,
      id: previous.id || payload.id,
      input: payload.input || previous.input || '',
      output: payload.output || previous.output || '',
      key: previous.key,
    }
  } else {
    timeline.push({
      type: 'tool',
      key: id || `tool-${timeline.length}`,
      ...payload,
    })
  }
  return timeline
}

export function snapshotTimeline(timeline) {
  return (timeline || []).map((item) => ({ ...item }))
}

export function timelineFromMessage(message) {
  if (message.timeline?.length) return message.timeline
  const timeline = []
  if (message.reasoning) {
    timeline.push({ type: 'reasoning', key: 'reasoning-0', text: message.reasoning })
  }
  for (const [index, activity] of (message.activities || []).entries()) {
    timeline.push({
      type: 'tool',
      key: activity.id || `tool-${index}`,
      ...activity,
    })
  }
  return timeline
}

function Chevron({ open, hoverOnly = false }) {
  return (
    <svg className={'row-chevron' + (open ? ' open' : '') + (hoverOnly ? ' hover-only' : '')}
      viewBox="0 0 12 12" width="12" height="12" aria-hidden="true">
      <path d="M4.3 2.4 8 6l-3.7 3.6" fill="none" stroke="currentColor"
        strokeWidth="1.7" strokeLinecap="round" strokeLinejoin="round" />
    </svg>
  )
}

function ToolDetail({ text }) {
  const lines = String(text || '').split('\n')
  return (
    <pre className="tool-detail">
      {lines.map((line, index) => {
        let cls = ''
        if (/^@@/.test(line)) cls = 'diff-hunk'
        else if (/^\+/.test(line) && !/^\+\+\+/.test(line)) cls = 'diff-add'
        else if (/^-/.test(line) && !/^---/.test(line)) cls = 'diff-del'
        else if (/^\$ /.test(line)) cls = 'shell-prompt'
        return (
          <span key={index} className={cls}>
            {line}{index < lines.length - 1 ? '\n' : ''}
          </span>
        )
      })}
    </pre>
  )
}

function toolDetailOf(item) {
  const name = bareName(item.name)
  const output = String(item.output || '')
  const input = String(item.input || '').trim()
  if (SHELL_NAMES.has(name)) {
    return [input ? `$ ${input}` : '', output].filter(Boolean).join('\n')
  }
  return output
}

function exitCodeOf(output) {
  const re = /\[exit\s+([^\]]+)\]/g
  let match
  let last = null
  while ((match = re.exec(output || ''))) last = match[1].trim()
  if (!last) return null
  return /^-?\d+$/.test(last) ? Number(last) : -1
}

function toolTagOf(item, turnEnded) {
  const output = String(item.output || '')
  if (item.status === 'running' && turnEnded) return { text: 'Stopped', danger: false }
  if (item.status === 'stopped' || output.trim() === 'Cancelled') return { text: 'Stopped', danger: false }
  if (/timed out after/i.test(output)) return { text: 'Timed out', danger: true }
  const code = exitCodeOf(output)
  if (code !== null && code !== 0) return { text: `Exit ${code}`, danger: true }
  if (item.status === 'failed') return { text: 'Failed', danger: true }
  return null
}

function ThoughtRow({ item, streaming, durationMs }) {
  const [open, setOpen] = useState(false)
  const text = item.text || ''
  const hasBody = !!text.trim()
  const heading = streaming ? reasoningHeading(text) : ''
  const title = streaming ? 'Thinking' : 'Thought'
  return (
    <div className="activity-row thought-row">
      <button type="button" className="row-head"
        onClick={() => hasBody && setOpen((value) => !value)}
        aria-expanded={open && hasBody}>
        <span className={'row-title' + (streaming ? ' shimmer-text' : '')}>{title}</span>
        {streaming && heading ? <span className="row-heading">{heading}</span> : null}
        {!streaming && durationMs > 0 ? (
          <span className="row-time">· {formatDurationShort(durationMs)}</span>
        ) : null}
        {hasBody && <Chevron open={open} hoverOnly />}
      </button>
      {open && hasBody && (
        <div className="thought-body">
          <Markdown text={text} />
        </div>
      )}
    </div>
  )
}

function ToolRow({ item, turnEnded }) {
  const running = item.status === 'running' && !turnEnded
  const tag = toolTagOf(item, turnEnded)
  const failed = !!tag?.danger || item.status === 'failed'
  const title = toolTitle(item.name)
  const subtitle = String(item.input || '').trim().replace(/\s+/g, ' ')
  const detail = toolDetailOf(item)
  const hasDetail = !!detail.trim()
  const defaultOpen = hasDetail && !running && isEditTool(item.name)
  const [userOpen, setUserOpen] = useState(null)
  const open = userOpen !== null ? userOpen : defaultOpen
  const toggle = () => {
    if (!hasDetail) return
    setUserOpen(!open)
  }
  return (
    <div className="activity-row tool-row-item">
      <button type="button" className="row-head"
        onClick={toggle} aria-expanded={open && hasDetail}
        title={subtitle || title}>
        <span className={'row-title' + (running ? ' shimmer-text' : '') + (failed ? ' danger' : '')}>
          {title}
        </span>
        {subtitle && (
          <span className={'row-subtitle' + (failed ? ' danger' : '')}>{subtitle}</span>
        )}
        {tag && <span className={'row-tag' + (tag.danger ? ' danger' : '')}>{tag.text}</span>}
        {hasDetail && <Chevron open={open} />}
      </button>
      {open && hasDetail && (
        <div className="row-body">
          <ToolDetail text={detail} />
        </div>
      )}
    </div>
  )
}

function parseWebResults(text) {
  const lines = String(text || '').split(/\r?\n/)
  const results = []
  let current = null
  for (const raw of lines) {
    const line = raw.trim()
    if (!line) continue
    const numbered = line.match(/^(\d+)[.)]\s+(.*)$/)
    if (numbered) {
      if (current) results.push(current)
      current = { index: numbered[1], title: numbered[2], url: '', snippet: '' }
      continue
    }
    if (!current) continue
    if (/^https?:\/\//i.test(line) && !current.url) {
      current.url = line
      continue
    }
    current.snippet = current.snippet ? `${current.snippet} ${line}` : line
  }
  if (current) results.push(current)
  return results.length ? results : null
}

function hostOf(url) {
  try { return new URL(url).hostname.replace(/^www\./, '') } catch { return '' }
}

function GlobeIcon() {
  return (
    <svg viewBox="0 0 20 20" width="16" height="16" aria-hidden="true">
      <circle cx="10" cy="10" r="6.8" fill="none" stroke="currentColor" strokeWidth="1.4" />
      <ellipse cx="10" cy="10" rx="3" ry="6.8" fill="none" stroke="currentColor" strokeWidth="1.2" />
      <path d="M3.4 10h13.2M4.7 6.4h10.6M4.7 13.6h10.6" fill="none"
        stroke="currentColor" strokeWidth="1.1" strokeLinecap="round" />
    </svg>
  )
}

function WebSearchRow({ item, turnEnded }) {
  const running = item.status === 'running' && !turnEnded
  const tag = toolTagOf(item, turnEnded)
  const query = String(item.input || '').trim()
  const output = String(item.output || '')
  const results = parseWebResults(output)
  const resultCount = results?.length || 0
  const hasDetail = !!output.trim() || resultCount > 0
  const defaultOpen = hasDetail && !running && resultCount > 0 && results.length === 1
  const [userOpen, setUserOpen] = useState(null)
  const open = userOpen !== null ? userOpen : defaultOpen
  const toggle = () => {
    if (!hasDetail) return
    setUserOpen(!open)
  }
  return (
    <div className={'activity-row web-search-row' + (running ? ' running' : '')}>
      <button type="button" className="row-head web-search-head"
        onClick={toggle} aria-expanded={open && hasDetail}
        title={query || 'Web Search'}>
        <span className={'web-search-globe' + (running ? ' running' : '')}>
          <GlobeIcon />
        </span>
        <span className={'row-title' + (running ? ' shimmer-text' : '')}>Web Search</span>
        {query && <span className="row-subtitle">{query}</span>}
        {!running && resultCount > 0 && (
          <span className="row-tag muted">{plural(resultCount, 'result', 'results')}</span>
        )}
        {tag && <span className={'row-tag' + (tag.danger ? ' danger' : '')}>{tag.text}</span>}
        {hasDetail && <Chevron open={open} />}
      </button>
      {running && (
        <div className="web-search-progress" aria-hidden="true"><span /></div>
      )}
      {open && hasDetail && (
        <div className="row-body web-search-body">
          {results ? (
            <ol className="web-results">
              {results.map((result, index) => (
                <li key={index} style={{ animationDelay: `${Math.min(index, 8) * 45}ms` }}>
                  <span className="web-result-index">{result.index}</span>
                  <span className="web-result-copy">
                    {result.url ? (
                      <a className="web-result-title" href={result.url} target="_blank" rel="noreferrer noopener">
                        {result.title}
                      </a>
                    ) : (
                      <span className="web-result-title">{result.title}</span>
                    )}
                    {result.url && (
                      <a className="web-result-url" href={result.url} target="_blank" rel="noreferrer noopener">
                        {hostOf(result.url) || result.url}
                      </a>
                    )}
                    {result.snippet && <span className="web-result-snippet">{result.snippet}</span>}
                  </span>
                </li>
              ))}
            </ol>
          ) : (
            <pre className="tool-detail">{output}</pre>
          )}
        </div>
      )}
      {open && running && !output && (
        <div className="row-body web-search-body">
          <div className="web-search-skeleton" aria-hidden="true">
            <span /><span /><span />
          </div>
        </div>
      )}
    </div>
  )
}

function groupSummary(run) {
  let reads = 0
  let searches = 0
  let edits = 0
  let shells = 0
  let others = 0
  let thoughts = 0
  for (const { item } of run) {
    if (item.type === 'reasoning') { thoughts += 1; continue }
    if (isReadTool(item.name)) reads += 1
    else if (isSearchTool(item.name)) searches += 1
    else if (isEditTool(item.name)) edits += 1
    else if (isShellTool(item.name)) shells += 1
    else others += 1
  }
  const parts = []
  if (reads) parts.push(plural(reads, 'read', 'reads'))
  if (searches) parts.push(plural(searches, 'search', 'searches'))
  if (edits) parts.push(plural(edits, 'edit', 'edits'))
  if (shells) parts.push(plural(shells, 'shell', 'shells'))
  if (others) parts.push(plural(others, 'tool', 'tools'))
  if (thoughts) parts.push(plural(thoughts, 'thought', 'thoughts'))
  return parts.join(' · ')
}

function GroupBlock({ run, running, streamingThoughtIndex, renderItem }) {
  const [userOpen, setUserOpen] = useState(null)
  const groupRunning = running && run.some(({ item, index }) =>
    (item.type === 'reasoning' && index === streamingThoughtIndex)
    || (item.type === 'tool' && item.status === 'running'))
  const open = userOpen !== null ? userOpen : groupRunning
  const summary = groupSummary(run)
  return (
    <div className="activity-group">
      <button type="button" className="row-head group-head"
        onClick={() => setUserOpen(!open)} aria-expanded={open}>
        <span className="row-title">{groupRunning ? 'Exploring' : 'Explored'}</span>
        {summary && <span className="row-summary">{summary}</span>}
        <Chevron open={open} />
      </button>
      {open && (
        <div className="group-children">
          {run.map((entry) => renderItem(entry))}
        </div>
      )}
    </div>
  )
}

export function ThinkingActivity({ timeline, running = false, thinkingMs = 0 }) {
  const items = (timeline || []).filter(Boolean)
  if (!items.length) return null

  const lastIndex = items.length - 1
  const streamingThoughtIndex = running && items[lastIndex]?.type === 'reasoning'
    ? lastIndex : -1
  const reasoningCount = items.filter((item) => item.type === 'reasoning').length

  const renderItem = ({ item, index }) => {
    const key = `${item.key || item.type}-${index}`
    if (item.type === 'reasoning') {
      return (
        <ThoughtRow
          key={key}
          item={item}
          streaming={index === streamingThoughtIndex}
          durationMs={item.durationMs || (reasoningCount === 1 ? thinkingMs : 0)}
        />
      )
    }
    if (isWebSearchTool(item.name)) {
      return <WebSearchRow key={key} item={item} turnEnded={!running} />
    }
    return <ToolRow key={key} item={item} turnEnded={!running} />
  }

  const segments = []
  let cursor = 0
  while (cursor < items.length) {
    if (isGroupableItem(items[cursor])) {
      let end = cursor
      while (end < items.length && isGroupableItem(items[end])) end += 1
      if (end - cursor > 1) {
        const run = []
        for (let index = cursor; index < end; index += 1) run.push({ item: items[index], index })
        segments.push({ type: 'group', key: `group-${cursor}-${items[cursor].key || cursor}`, run })
      } else {
        segments.push({ type: 'item', key: `item-${cursor}`, entry: { item: items[cursor], index: cursor } })
      }
      cursor = end
    } else {
      segments.push({ type: 'item', key: `item-${cursor}`, entry: { item: items[cursor], index: cursor } })
      cursor += 1
    }
  }

  return (
    <div className="activity-timeline">
      {segments.map((segment) => (
        segment.type === 'group' ? (
          <GroupBlock
            key={segment.key}
            run={segment.run}
            running={running}
            streamingThoughtIndex={streamingThoughtIndex}
            renderItem={renderItem}
          />
        ) : (
          <div key={segment.key} className="activity-segment">
            {renderItem(segment.entry)}
          </div>
        )
      ))}
    </div>
  )
}

export function WorkingLine({ status = 'Thinking', heading = '', startedAt = 0 }) {
  const [elapsed, setElapsed] = useState(0)
  useEffect(() => {
    const start = startedAt || Date.now()
    const tick = () => setElapsed(Math.max(0, Date.now() - start))
    tick()
    const timer = setInterval(tick, 250)
    return () => clearInterval(timer)
  }, [startedAt])

  return (
    <div className="working-line" role="status" aria-live="polite">
      <LogoOrb size={20} running />
      <span className="working-word shimmer-text">{status}</span>
      {heading && <span className="working-heading">{heading}</span>}
      <span className="working-time">· {formatElapsed(elapsed)}</span>
    </div>
  )
}
