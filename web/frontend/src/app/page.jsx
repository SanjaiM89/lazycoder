'use client'

import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import Sidebar from '../components/Sidebar'
import Composer from '../components/Composer'
import ArtifactPane from '../components/ArtifactPane'
import SettingsPage from '../components/SettingsPage'
import AuthModal from '../components/AuthModal'
import Markdown from '../components/Markdown'
import ImageViewer from '../components/ImageViewer'
import {
  ThinkingActivity, WorkingLine, applyReasoningDelta, applyToolEvent,
  reasoningHeading, snapshotTimeline, timelineFromMessage,
} from '../components/Activity'
import {
  apiFetch, authHeaders, loadEndpoints, loadPrefs, savePrefs, getStoredUser, setToken,
  downloadDocument, downloadText, extractArtifacts, stripArtifacts, greetingForHour, fileToBase64, fileUrl,
} from '../lib/api'

const HOUSE_MODELS = [
  { provider: 'house', id: 'muse-ember-1.1-free', label: 'Muse Ember 1.1', efforts: ['low', 'high', 'max'] },
  { provider: 'house', id: 'subq-savant-1.4-free', label: 'SubQ Savant 1.4', efforts: ['low', 'high', 'max'] },
]
// Free models served by the OpenCode CLI (`opencode models | grep '^opencode/'`).
// Ids are already provider-qualified because the CLI runs them as
// `opencode run --model opencode/<name>`. Retired models must be removed here:
// the backend rotates through the same list when the free tier meters one out.
const OPENCODE_FREE_MODELS = [
  { id: 'opencode/big-pickle', label: 'Big Pickle' },
  { id: 'opencode/deepseek-v4.1-flash-free', label: 'DeepSeek V4.1 Flash' },
  { id: 'opencode/flint-v1.1-free', label: 'Flint v1.1' },
  { id: 'opencode/hy4-flash-free', label: 'HY4 Flash' },
  { id: 'opencode/iceman-free', label: 'Iceman' },
  { id: 'opencode/mimo-v2.6-flash-free', label: 'MiMo v2.6 Flash' },
  { id: 'opencode/muse-ember-1.1-free', label: 'Muse Ember 1.1' },
  { id: 'opencode/nemotron-3.5-lightning-free', label: 'Nemotron 3.5 Lightning' },
  { id: 'opencode/nemotron-3.5-super-vl-free', label: 'Nemotron 3.5 Super VL' },
  { id: 'opencode/subq-savant-1.4-free', label: 'SubQ Savant 1.4' },
]
const CACHE_KEY = 'lazycoder-web-cache-v2'

function loadCache() {
  try { return JSON.parse(localStorage.getItem(CACHE_KEY) || '{"sessions":[]}') } catch { return { sessions: [] } }
}
function saveCache(sessions) {
  try { localStorage.setItem(CACHE_KEY, JSON.stringify({ sessions: sessions.slice(0, 40) })) } catch { /* full */ }
}
function sessionMarkdown(session, messages) {
  const lines = [`# ${session?.title || 'Chat'}`, '']
  for (const message of messages || [])
    lines.push(message.role === 'user' ? '## You' : '## LazyCoder', '', message.content || '', '')
  return lines.join('\n')
}

export default function Page() {
  const [prefs, setPrefs] = useState(loadPrefs())
  const [endpoints, setEndpoints] = useState([])
  const [user, setUser] = useState(null)
  const [sessions, setSessions] = useState([])
  const [projects, setProjects] = useState([])
  const [projectFilter, setProjectFilter] = useState(null)
  const [activeId, setActiveId] = useState(null)
  const [messages, setMessages] = useState([])
  const [input, setInput] = useState('')
  const [busy, setBusy] = useState(false)
  const [skills, setSkills] = useState([])
  const [selectedSkills, setSelectedSkills] = useState([])
  const [mcpCount, setMcpCount] = useState(0)
  const [attachments, setAttachments] = useState([])
  const [effort, setEffort] = useState('auto')
  const [activeModel, setActiveModel] = useState({ provider: 'house', id: 'muse-ember-1.1-free', label: 'Muse Ember 1.1' })
  const [sidebarHidden, setSidebarHidden] = useState(false)
  const [settingsOpen, setSettingsOpen] = useState(false)
  const [settingsSection, setSettingsSection] = useState('models')
  const [authOpen, setAuthOpen] = useState(false)
  const [searchOpen, setSearchOpen] = useState(false)
  const [searchQuery, setSearchQuery] = useState('')
  const [searchResults, setSearchResults] = useState([])
  const [artifact, setArtifact] = useState(null)
  const [viewerImage, setViewerImage] = useState(null)
  const [backendDown, setBackendDown] = useState(false)
  const [contextInfo, setContextInfo] = useState(null)
  const scrollRef = useRef(null)
  const inputRef = useRef(null)
  const abortRef = useRef(null)

  // ---- loading ------------------------------------------------------------
  const refreshSessions = useCallback(async (project = projectFilter) => {
    try {
      const query = project ? `?project=${encodeURIComponent(project)}` : ''
      const list = await apiFetch(`/api/sessions${query}`)
      setSessions(list || [])
      setBackendDown(false)
      return list || []
    } catch {
      setBackendDown(true)
      const cached = loadCache().sessions.filter((session) =>
        !project || session.project_id === project)
      setSessions(cached)
      return cached
    }
  }, [projectFilter])

  const refreshProjects = useCallback(async () => {
    try { setProjects(await apiFetch('/api/projects') || []) } catch { setProjects([]) }
  }, [])

  const refreshSkills = useCallback(async () => {
    try { setSkills(await apiFetch('/api/skills') || []) } catch { setSkills([]) }
  }, [])

  const refreshMcpCount = useCallback(async () => {
    try {
      const servers = await apiFetch('/api/mcp/servers') || []
      setMcpCount(servers.filter((server) => server.enabled !== false).length)
    } catch { setMcpCount(0) }
  }, [])

  const refreshAll = useCallback(() => {
    refreshSessions(); refreshProjects(); refreshSkills(); refreshMcpCount()
  }, [refreshSessions, refreshProjects, refreshSkills, refreshMcpCount])

  useEffect(() => {
    setEndpoints(loadEndpoints())
    setUser(getStoredUser())
    const params = new URLSearchParams(window.location.search)
    if (params.get('signin') === '1') setAuthOpen(true)
    refreshAll()
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [])

  useEffect(() => {
    document.body.classList.toggle('no-motion', prefs.animations === false)
  }, [prefs.animations])

  useEffect(() => {
    if (scrollRef.current) scrollRef.current.scrollTop = scrollRef.current.scrollHeight
  }, [messages, artifact])

  useEffect(() => {
    if (!searchOpen) return
    let cancelled = false
    const run = async () => {
      try {
        const results = await apiFetch(`/api/sessions?search=${encodeURIComponent(searchQuery)}&limit=30`)
        if (!cancelled) setSearchResults(results || [])
      } catch {
        if (!cancelled) {
          setSearchResults(loadCache().sessions.filter((session) =>
            (session.title || '').toLowerCase().includes(searchQuery.toLowerCase())))
        }
      }
    }
    const timer = setTimeout(run, 180)
    return () => { cancelled = true; clearTimeout(timer) }
  }, [searchOpen, searchQuery])

  useEffect(() => {
    const onKey = (event) => {
      if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'k') {
        event.preventDefault(); setSearchOpen((value) => !value)
      }
      if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'n') {
        event.preventDefault(); newChat()
      }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [activeId])

  // ---- session ops ----------------------------------------------------------
  const newChat = () => {
    abortRef.current?.abort()
    setActiveId(null)
    setMessages([])
    setAttachments([])
    setArtifact(null)
    setViewerImage(null)
    setContextInfo(null)
    setInput('')
    setBusy(false)
    requestAnimationFrame(() => inputRef.current?.focus())
  }

  const cacheSession = (session, sessionMessages) => {
    const cache = loadCache()
    const entry = { ...session, messages: sessionMessages }
    const next = [entry, ...cache.sessions.filter((item) => item.id !== session.id)]
    saveCache(next)
  }

  const openSession = async (session) => {
    setActiveId(session.id)
    setArtifact(null)
    setAttachments([])
    setContextInfo(null)
    if (session.messages?.length) {
      setMessages(session.messages)
      return
    }
    try {
      const full = await apiFetch(`/api/sessions/${session.id}`)
      const loaded = (full.messages || []).map((message) => ({
        role: message.role, content: message.content, model: message.model,
        attachments: message.attachments || [],
        reasoning: message.reasoning || '',
        timeline: message.timeline || [],
        activities: message.activities || [],
      }))
      setMessages(loaded)
      cacheSession({ ...session, ...full }, loaded)
      if (full.project_id) setProjectFilter(full.project_id)
    } catch {
      const cached = loadCache().sessions.find((item) => item.id === session.id)
      setMessages(cached?.messages || [])
    }
    requestAnimationFrame(() => inputRef.current?.focus())
  }

  const deleteSession = async (id) => {
    setSessions((current) => current.filter((session) => session.id !== id))
    saveCache(loadCache().sessions.filter((session) => session.id !== id))
    if (id === activeId) newChat()
    try { await apiFetch(`/api/sessions/${id}`, { method: 'DELETE' }) } catch { /* offline */ }
  }

  const patchSession = async (id, patch) => {
    setSessions((current) => current.map((session) =>
      session.id === id ? { ...session, ...patch } : session))
    try { await apiFetch(`/api/sessions/${id}`, { method: 'PATCH', body: JSON.stringify(patch) }) } catch { /* offline */ }
  }

  const createProject = async (name) => {
    try {
      const created = await apiFetch('/api/projects', { method: 'POST', body: JSON.stringify({ name }) })
      await refreshProjects()
      if (created?.id) setProjectFilter(created.id)
    } catch { /* offline */ }
  }

  const deleteProject = async (id) => {
    try { await apiFetch(`/api/projects/${id}`, { method: 'DELETE' }) } catch { /* offline */ }
    if (projectFilter === id) setProjectFilter(null)
    await refreshProjects()
    refreshSessions(projectFilter === id ? null : projectFilter)
  }

  // ---- attachments ------------------------------------------------------------
  const attachFiles = async (files) => {
    const added = []
    for (const file of files) {
      const base = { name: file.name, mime: file.type || '', size: file.size }
      try {
        const dataBase64 = await fileToBase64(file)
        const result = await apiFetch('/api/files', {
          method: 'POST',
          body: JSON.stringify({ name: file.name, mime: file.type, sessionId: activeId || '', dataBase64 }),
        })
        const isImage = (result.kind || '').startsWith('image') || (file.type || '').startsWith('image/')
        const attachment = {
          ...base, id: result.id, kind: result.kind || 'txt', text: result.text || '',
          url: result.id ? fileUrl(result.id) : '',
          previewUrl: isImage ? `data:${file.type || 'image/png'};base64,${dataBase64}` : '',
        }
        added.push(attachment)
        // Open parsed spreadsheets/documents in the artifact editor so the
        // user can fix values/cells and download the edited file.
        const parsed = result.parsed
        if (parsed && (parsed.sheets?.length || parsed.table)) {
          setArtifact({
            title: parsed.title || file.name.replace(/\.[^.]+$/, ''),
            kind: parsed.kind === 'csv' ? 'csv' : 'xlsx',
            doc: {
              kind: parsed.kind === 'csv' ? 'csv' : 'xlsx',
              title: parsed.title || file.name.replace(/\.[^.]+$/, ''),
              sheets: parsed.sheets,
              table: parsed.table,
            },
          })
        } else if ((parsed?.kind === 'pptx' || parsed?.kind === 'docx') && result.id) {
          setArtifact({
            title: parsed.title || file.name.replace(/\.[^.]+$/, ''),
            kind: parsed.kind, fileId: result.id, mime: result.mime || file.type || '', name: file.name, doc: null,
          })
        } else if (parsed?.text && parsed.kind === 'pdf') {
          setArtifact({
            title: parsed.title || file.name.replace(/\.[^.]+$/, ''),
            kind: parsed.kind,
            doc: {
              kind: parsed.kind,
              title: parsed.title || file.name.replace(/\.[^.]+$/, ''),
              sections: [{ heading: '', body: parsed.text }],
            },
          })
        }
      } catch {
        // Offline fallback: read plain-text formats directly in the browser.
        try {
          const text = (await file.text()).slice(0, 30000)
          added.push({ ...base, kind: 'txt', text })
        } catch { /* skip unreadable file */ }
      }
    }
    if (added.length) setAttachments((current) => [...current, ...added])
  }

  // ---- model routing ------------------------------------------------------------
  const modelGroups = useMemo(() => {
    const endpointItems = []
    for (const endpoint of endpoints) {
      if (!endpoint.model) continue
      const id = `${endpoint.id}::${endpoint.model}`
      endpointItems.push({
        id, label: endpoint.model, meta: endpoint.name || endpoint.baseUrl,
        efforts: ['low', 'medium', 'high'],
        current: activeModel.provider === 'endpoint' && activeModel.id === endpoint.model,
      })
    }
    return [
      {
        id: 'house', label: 'LazyCoder Models', note: 'Unlimited',
        items: HOUSE_MODELS.map((model) => ({
          id: model.id, label: model.label, unlimited: true, efforts: model.efforts,
          current: activeModel.provider === 'house' && activeModel.id === model.id,
        })),
      },
      {
        id: 'endpoint', label: 'Custom Endpoint',
        note: endpoints.length ? '' : 'Add your own key in Settings',
        items: endpointItems,
      },
      {
        id: 'opencode', label: 'OpenCode', note: 'Free models via the OpenCode CLI',
        items: OPENCODE_FREE_MODELS.map((model) => ({
          id: model.id, label: model.label, meta: 'free',
          current: activeModel.provider === 'opencode' && activeModel.id === model.id,
          efforts: ['low', 'medium', 'high', 'max'],
        })),
      },
      {
        id: 'antigravity', label: 'Antigravity', note: 'Uses the local Antigravity CLI when available',
        items: [{ id: 'antigravity', label: 'Antigravity', meta: 'CLI', current: activeModel.provider === 'antigravity', efforts: ['low', 'medium', 'high'] }],
      },
    ]
  }, [activeModel, endpoints])

  const selectedModelKey = activeModel.provider === 'endpoint'
    ? `endpoint:${activeModel.endpointId || ''}::${activeModel.id}`
    : `${activeModel.provider}:${activeModel.id}`

  const selectModel = (key) => {
    const separator = key.indexOf(':')
    const group = key.slice(0, separator)
    const rest = key.slice(separator + 1)
    let next
    if (group === 'house') {
      const found = HOUSE_MODELS.find((model) => model.id === rest)
      next = { provider: 'house', id: rest, label: found?.label || rest }
    } else if (group === 'endpoint') {
      const [endpointId, ...modelParts] = rest.split('::')
      const modelId = modelParts.join('::')
      next = { provider: 'endpoint', id: modelId, label: modelId, endpointId }
      if (!endpointId) {
        const fallback = endpoints[0]
        next = { provider: 'endpoint', id: modelId, label: modelId, endpointId: fallback?.id }
      }
    } else if (group === 'opencode') {
      const found = OPENCODE_FREE_MODELS.find((model) => model.id === rest)
      next = { provider: 'opencode', id: rest, label: found?.label || rest }
    } else {
      next = { provider: group, id: rest, label: group === 'antigravity' ? 'Antigravity' : rest }
    }
    setActiveModel(next)
    const available = group === 'house'
      ? HOUSE_MODELS.find((model) => model.id === next.id)?.efforts
      : ['low', 'medium', 'high', 'max']
    if (effort !== 'auto' && available && !available.includes(effort)) setEffort('auto')
  }

  const routeHeaders = () => {
    const headers = { 'Content-Type': 'application/json' }
    if (activeModel.provider === 'endpoint') {
      const endpoint = endpoints.find((entry) => entry.id === activeModel.endpointId)
        || endpoints.find((entry) => entry.model === activeModel.id)
        || endpoints[0]
      if (endpoint?.baseUrl) headers['x-lazycoder-base-url'] = endpoint.baseUrl
      if (endpoint?.apiKey) headers['x-lazycoder-api-key'] = endpoint.apiKey
      headers['x-lazycoder-engine'] = 'local'
      headers['x-lazycoder-model'] = activeModel.id
    } else if (activeModel.provider === 'opencode' || activeModel.provider === 'antigravity') {
      headers['x-lazycoder-engine'] = activeModel.provider
      headers['x-lazycoder-model'] = activeModel.id === activeModel.provider ? '' : activeModel.id
    } else if (activeModel.provider === 'house') {
      // The LazyCoder house endpoint is currently unreachable (Cloudflare
      // 530). Run the same named models through the OpenCode CLI instead, so
      // the chat gets streaming text, thinking and tool activity.
      headers['x-lazycoder-engine'] = 'opencode'
      headers['x-lazycoder-model'] = activeModel.id.startsWith('opencode/')
        ? activeModel.id : `opencode/${activeModel.id}`
    } else {
      headers['x-lazycoder-engine'] = 'local'
      headers['x-lazycoder-model'] = activeModel.id
    }
    return headers
  }

  // ---- sending -------------------------------------------------------------------
  const stop = () => { abortRef.current?.abort(); abortRef.current = null; setBusy(false) }

  const persistArtifact = async (doc, sessionId) => {
    try {
      await apiFetch('/api/artifacts', {
        method: 'POST',
        body: JSON.stringify({
          session_id: sessionId, title: doc.title || 'Untitled',
          kind: doc.kind || 'md', content: JSON.stringify(doc),
        }),
      })
    } catch { /* offline: artifact still downloadable from the pane */ }
  }

  const send = async (text, options = {}) => {
    const trimmed = (text ?? input).trim()
    if ((!trimmed && !(options.skillNames || []).length) || busy) return
    const baseHistory = options.baseHistory || messages
    const id = activeId || crypto.randomUUID()
    if (!activeId) setActiveId(id)
    const sourceAttachments = options.attachments !== undefined ? options.attachments : attachments
    const sentAttachments = sourceAttachments.map((file) => ({ ...file }))
    const history = [...baseHistory, {
      role: 'user', content: trimmed,
      ...(sentAttachments.length ? { attachments: sentAttachments } : {}),
    }]
    const project = projects.find((entry) => entry.id === projectFilter)
    const runStartedAt = Date.now()
    setMessages([...history, {
      role: 'assistant', content: '', reasoning: '', timeline: [], activities: [],
      startedAt: runStartedAt,
    }])
    setInput('')
    if (options.attachments === undefined) setAttachments([])
    setBusy(true)

    const headers = authHeaders({
      ...routeHeaders(),
      'x-lazycoder-session-id': id,
    })
    const controller = new AbortController()
    abortRef.current = controller
    let assistantText = ''
    let reasoningText = ''
    let timeline = []
    let fileArtifact = null
    const timelineSnapshot = () => snapshotTimeline(timeline)
    const activitiesOf = (items) => items
      .filter((item) => item.type === 'tool')
      .map(({ id: toolId, name, status, input, output }) => ({
        id: toolId, name, status, input, output,
      }))
    const render = (patch = {}) => {
      const snapshot = timelineSnapshot()
      setMessages([...history, {
        role: 'assistant', content: assistantText, reasoning: reasoningText,
        timeline: snapshot, activities: activitiesOf(snapshot), startedAt: runStartedAt,
        ...patch,
      }])
    }
    try {
      const response = await fetch('/api/chat', {
        method: 'POST', headers, signal: controller.signal,
        body: JSON.stringify({
          model: activeModel.id,
          stream: true,
          effort,
          sessionId: id,
          projectId: projectFilter || '',
          projectInstruction: project?.description || '',
          skillNames: options.skillNames || selectedSkills,
          skills: [],
          files: sentAttachments.map((file) => ({
            id: file.id || '', name: file.name, text: file.text || '',
            kind: file.kind || '', mime: file.mime || '',
          })),
          memory: prefs.memoryEnabled !== false,
          memoryGenerate: prefs.memoryGenerate !== false,
          mcp: true,
          ...(prefs.builtins ? { builtins: prefs.builtins } : {}),
          messages: history.map((message) => ({ role: message.role, content: message.content })),
        }),
      })
      if (!response.ok || !response.body) {
        const detail = await response.text().catch(() => '')
        throw new Error(detail || `Request failed (${response.status})`)
      }
      const reader = response.body.getReader()
      const decoder = new TextDecoder()
      let buffer = ''
      for (;;) {
        const { done, value } = await reader.read()
        if (done) break
        buffer += decoder.decode(value, { stream: true })
        const lines = buffer.split('\n')
        buffer = lines.pop() || ''
        for (const line of lines) {
          const payload = line.startsWith('data:') ? line.slice(5).trim() : ''
          if (!payload || payload === '[DONE]') continue
          let event
          try { event = JSON.parse(payload) } catch { continue }
          // Tool activity events from the backend MCP loop.
          const toolEvent = event['lazycoder_event']
          if (toolEvent === 'context') {
            setContextInfo(event)
            continue
          }
          if (toolEvent === 'tool') {
            applyToolEvent(timeline, event)
            render()
            continue
          }
          if (toolEvent === 'artifact') {
            // A real file created in the workspace (PDF, XLSX, image…) opens in the side panel.
            fileArtifact = {
              title: String(event.name || 'file').replace(/\.[^.]+$/, ''),
              kind: event.kind || 'file',
              fileId: event.id,
              mime: event.mime || '',
              name: event.name || 'file',
              doc: null,
            }
            setArtifact(fileArtifact)
            continue
          }
          const delta = event.choices?.[0]?.delta || {}
          const reasoningDelta = delta.reasoning_content || delta.reasoning || ''
          if (reasoningDelta) {
            reasoningText += reasoningDelta
            applyReasoningDelta(timeline, reasoningDelta)
            render()
          }
          if (delta.content) { assistantText += delta.content; render() }
        }
      }
      const endedAt = Date.now()
      const finalTimeline = timelineSnapshot().map((item) =>
        item.type === 'reasoning'
          ? { ...item, durationMs: item.durationMs || Math.max(0, endedAt - (item.startedAt || runStartedAt)) }
          : item)
      const finalActivities = activitiesOf(finalTimeline)
      render({ timeline: finalTimeline, activities: finalActivities })
      const finalMessages = [...history, {
        role: 'assistant', content: assistantText, reasoning: reasoningText,
        timeline: finalTimeline, activities: finalActivities, startedAt: runStartedAt,
      }]
      const found = extractArtifacts(assistantText)
      if (fileArtifact) {
        setArtifact(fileArtifact)
      } else if (found.length) {
        const last = found[found.length - 1]
        setArtifact({ title: last.title, kind: last.kind, doc: last.doc })
        persistArtifact(last.doc, id)
      }
      cacheSession(
        {
          id,
          title: trimmed.slice(0, 80) || sentAttachments[0]?.name?.slice(0, 80) || 'Chat',
          project_id: projectFilter, updated_at: new Date().toISOString(),
        },
        finalMessages.map((message) => ({
          role: message.role, content: message.content,
          ...(message.attachments?.length ? { attachments: message.attachments } : {}),
          ...(message.reasoning ? { reasoning: message.reasoning } : {}),
          ...(message.timeline?.length ? { timeline: message.timeline } : {}),
          ...(message.activities?.length ? { activities: message.activities } : {}),
        })),
      )
      refreshSessions()
    } catch (error) {
      if (error.name !== 'AbortError') {
        setMessages([...history, {
          role: 'assistant',
          content: `Error: ${error.message}\n\nCheck Settings → Models & keys for your endpoint, or pick a LazyCoder model and try again.`,
          reasoning: '', timeline: [], activities: [], startedAt: runStartedAt, error: true,
        }])
      }
    } finally {
      abortRef.current = null
      setBusy(false)
    }
  }

  const retryLast = () => {
    const lastUserIndex = [...messages].reverse().findIndex((message) => message.role === 'user')
    if (lastUserIndex < 0) return
    const index = messages.length - 1 - lastUserIndex
    const target = messages[index]
    send(target.content, {
      baseHistory: messages.slice(0, index),
      attachments: target.attachments || [],
    })
  }

  const editMessage = (index) => {
    const target = messages[index]
    setInput(target.content)
    setAttachments((target.attachments || []).map((item) => ({ ...item })))
    setMessages(messages.slice(0, index))
    requestAnimationFrame(() => inputRef.current?.focus())
  }

  const copyText = async (text) => {
    try { await navigator.clipboard.writeText(text) } catch { /* clipboard unavailable */ }
  }

  const exportCurrentChat = () => {
    if (!messages.length) return
    const title = sessions.find((session) => session.id === activeId)?.title || 'Chat'
    downloadText(sessionMarkdown({ title }, messages), `${title.replace(/[^\w-]+/g, '-').toLowerCase() || 'chat'}.md`, 'text/markdown')
  }

  const openSettings = (sectionId = 'models') => { setSettingsSection(sectionId); setSettingsOpen(true) }

  const signOut = async () => {
    try { await apiFetch('/api/auth/logout', { method: 'POST', body: '{}' }) } catch { /* offline */ }
    setToken('', null)
    setUser(null)
    refreshAll()
  }

  const activeSession = sessions.find((session) => session.id === activeId)
  const activeProject = projects.find((entry) => entry.id === (activeSession?.project_id || projectFilter))
  const lastAssistantIndex = [...messages].reverse().findIndex((message) => message.role === 'assistant')


  const composerElement = (
        <Composer
          inputRef={inputRef}
          input={input}
          onInputChange={setInput}
          onSend={(text, opts) => send(text, opts)}
          busy={busy}
          onStop={stop}
          modelLabel={activeModel.label}
          effort={effort}
          modelGroups={modelGroups}
          selectedModelKey={selectedModelKey}
          onSelectModel={selectModel}
          onEffort={setEffort}
          skills={skills}
          selectedSkills={selectedSkills}
          onToggleSkill={(name, on) => setSelectedSkills((current) =>
            on ? [...new Set([...current, name])] : current.filter((entry) => entry !== name))}
          attachments={attachments}
          onAttachFiles={attachFiles}
          onRemoveAttachment={(index) => setAttachments((current) => current.filter((_, i) => i !== index))}
          mcpCount={mcpCount}
          onOpenSettings={openSettings}
          onNewChat={newChat}
          onExportChat={exportCurrentChat}
          enterToSend={prefs.enterToSend !== false}
        />)

  return (
    <div className="app">
      <Sidebar
        sessions={sessions}
        projects={projects}
        activeId={activeId}
        projectFilter={projectFilter}
        user={user}
        hidden={sidebarHidden}
        onNewChat={newChat}
        onOpenSession={openSession}
        onDeleteSession={deleteSession}
        onRenameSession={(id, title) => patchSession(id, { title })}
        onToggleStar={(session) => patchSession(session.id, { starred: !session.starred })}
        onSelectProject={(id) => { setProjectFilter(id); refreshSessions(id) }}
        onCreateProject={createProject}
        onDeleteProject={deleteProject}
        onOpenSettings={openSettings}
        onOpenSearch={() => setSearchOpen(true)}
        onSignIn={() => setAuthOpen(true)}
        onSignOut={signOut}
      />

      <div className="main">
        <div className="topbar">
          <button type="button" className="icon-btn" aria-label="Toggle sidebar"
            onClick={() => setSidebarHidden((value) => !value)}>{sidebarHidden ? '☰' : '◀'}</button>
          <span className="title">{activeSession?.title || (messages.length ? messages[0]?.content?.slice(0, 60) : 'New chat')}</span>
          {activeProject && <span className="project-pill" title={activeProject.description || ''}>{activeProject.name}</span>}
          {backendDown && <span className="project-pill" title="Backend unreachable — showing cached chats">offline cache</span>}
          {contextInfo && contextInfo.window > 0 && (
            <span className="project-pill" title={`Estimated context ${contextInfo.tokens} of ${contextInfo.window} tokens${contextInfo.compacted ? ` — ${contextInfo.dropped} older messages auto-compacted` : ''}`}>
              Context {Math.min(100, Math.round((contextInfo.tokens / contextInfo.window) * 100))}%{contextInfo.compacted ? ' · auto-compacted' : ''}
            </span>
          )}
          <span className="spacer" />
          <button type="button" className="icon-btn" aria-label="Search chats" onClick={() => setSearchOpen(true)}>⌕</button>
          <button type="button" className="icon-btn" aria-label="Export chat" disabled={!messages.length}
            onClick={exportCurrentChat}>⤓</button>
          <button type="button" className="icon-btn" aria-label="Settings" onClick={() => openSettings('models')}>⚙</button>
        </div>

        <div className="chat-layout">
          <div className="chat-column">
            <div className="scroll" ref={scrollRef}>
              <div className="center">
                {messages.length === 0 ? (
                  <div className="hero">
                    <h1 className="greeting">{greetingForHour(new Date().getHours())}. How can <span className="accent">LazyCoder</span> help?</h1>
                    <p className="hero-sub">Ask a question, build a spreadsheet or document, attach a PDF or Excel file to edit it, or turn on a skill or connector with the ＋ menu.</p>
                    <div className="suggestion-row">
                      <button type="button" className="suggestion-chip" onClick={() => { setInput('Create a spreadsheet (.xlsx) titled "Budget" with monthly income and expenses, honest example numbers in INR. '); inputRef.current?.focus() }}>▦ Make a spreadsheet</button>
                      <button type="button" className="suggestion-chip" onClick={() => { setInput('Create a document titled "Project report" as a PDF with sections Summary and Details, plus a small table. '); inputRef.current?.focus() }}>▤ Draft a PDF report</button>
                      <button type="button" className="suggestion-chip" onClick={() => { setInput('Explain this like I am a beginner: '); inputRef.current?.focus() }}>💡 Explain a concept</button>
                      <button type="button" className="suggestion-chip" onClick={() => { setInput('Review the following code for bugs and suggest improvements:\n\n'); inputRef.current?.focus() }}>{'</>'} Review code</button>
                      <button type="button" className="suggestion-chip" onClick={() => { setInput('Help me write: '); inputRef.current?.focus() }}>✎ Help me write</button>
                    </div>
                    <div className="hero-composer">{composerElement}</div>
                  </div>
                ) : (
                  messages.map((message, index) => {
                    const artifacts = message.role === 'assistant' ? extractArtifacts(message.content || '') : []
                    const isLastAssistant = message.role === 'assistant'
                      && index === messages.length - 1 - lastAssistantIndex
                    const timeline = message.role === 'assistant'
                      ? (message.timeline?.length ? message.timeline : timelineFromMessage(message))
                      : []
                    const isStreamingLast = busy && isLastAssistant
                    const runningTool = timeline.some((item) => item.type === 'tool' && item.status === 'running')
                    const isError = message.role === 'assistant'
                      && (message.error || /^Error:/.test(message.content || ''))
                    return (
                      <div key={index} className={'msg ' + message.role}>
                        {message.role === 'user' ? (
                          <>
                            {message.attachments?.length > 0 && (
                              <div className="msg-attachments">
                                {message.attachments.map((attachment, ai) => {
                                  const info = typeof attachment === 'string' ? { name: attachment } : attachment
                                  const isImage = !!(info.previewUrl || info.kind === 'image'
                                    || (info.mime || '').startsWith('image/'))
                                  if (isImage) {
                                    const src = info.previewUrl || (info.id ? fileUrl(info.id) : info.url || '')
                                    if (!src) {
                                      return (
                                        <span key={ai} className="attach-chip">▣ {info.name || 'image'}</span>
                                      )
                                    }
                                    return (
                                      <button key={ai} type="button" className="msg-image-thumb"
                                        title={`Preview ${info.name || 'image'}`}
                                        onClick={() => setViewerImage({
                                          name: info.name || 'Image',
                                          src,
                                          downloadUrl: info.id ? fileUrl(info.id, true) : src,
                                        })}>
                                        <img src={src} alt={info.name || 'Attached image'} />
                                        <span className="msg-image-name">{info.name || 'Image'}</span>
                                      </button>
                                    )
                                  }
                                  return (
                                    <span key={ai} className="attach-chip" title={info.name}>
                                      <span aria-hidden="true">
                                        {info.kind === 'xlsx' || info.kind === 'csv' ? '▦'
                                          : info.kind === 'pdf' ? '▤' : '▣'}
                                      </span>
                                      {info.name || 'file'}
                                    </span>
                                  )
                                })}
                              </div>
                            )}
                            <div className="bubble">{message.content}</div>
                          </>
                        ) : (
                          <>
                            {timeline.length > 0 && (
                              <ThinkingActivity
                                timeline={timeline}
                                running={isStreamingLast}
                                thinkingMs={message.thinkingMs || 0}
                              />
                            )}
                            {isError ? (
                              <div className="error-banner" role="alert">
                                <span className="error-banner-icon" aria-hidden="true">!</span>
                                <div className="error-banner-copy">
                                  <div className="error-banner-title">Request failed</div>
                                  <div className="error-banner-detail">
                                    {String(message.content || '').replace(/^Error:\s*/, '')}
                                  </div>
                                </div>
                              </div>
                            ) : (
                              <div className="body">
                                <Markdown text={stripArtifacts(message.content || '')} />
                                {busy && index === messages.length - 1
                                  && <span className="streaming-cursor">▍</span>}
                              </div>
                            )}
                            {isStreamingLast && (
                              <WorkingLine
                                status={runningTool ? 'Working' : 'Thinking'}
                                heading={reasoningHeading(message.reasoning || '')}
                                startedAt={message.startedAt || 0}
                              />
                            )}
                            {!busy && isLastAssistant && message.role === 'assistant' && isError && (
                              <div className="retry-row">
                                <button type="button" className="retry-btn" onClick={retryLast}>
                                  ↻ Retry
                                </button>
                              </div>
                            )}
                            {artifacts.map((found, ai) => (
                              <div key={ai} className="artifact-card">
                                <span className="artifact-card-icon" aria-hidden="true">
                                  {found.kind === 'xlsx' || found.kind === 'csv' ? '▦' : '▤'}
                                </span>
                                <span className="artifact-card-copy">
                                  <span className="artifact-card-title">{found.title}</span>
                                  <span className="artifact-card-sub">.{found.kind} artifact · editable</span>
                                </span>
                                <button type="button" className="chip"
                                  onClick={() => setArtifact({ title: found.title, kind: found.kind, doc: found.doc })}>
                                  Open
                                </button>
                                <button type="button" className="chip primary"
                                  onClick={() => downloadDocument(found.doc).catch(() => {})}>
                                  ⤓ .{found.kind}
                                </button>
                              </div>
                            ))}
                          </>
                        )}
                        {!busy && message.content && (
                          <div className="msg-actions">
                            <button type="button" className="msg-action-btn" onClick={() => copyText(message.content)}>⧉ Copy</button>
                            {message.role === 'user' && (
                              <button type="button" className="msg-action-btn" onClick={() => editMessage(index)}>✎ Edit</button>
                            )}

                          </div>
                        )}
                      </div>
                    )
                  })
                )}
              </div>
            </div>

            {messages.length > 0 && composerElement}
          </div>

          {artifact && (
            <ArtifactPane
              key={artifact.title + ':' + (artifact.doc?.kind || '')}
              artifact={artifact}
              onClose={() => setArtifact(null)}
              onPersist={(doc) => persistArtifact(doc, activeId || '')}
              onOpenImage={(image) => setViewerImage(image)}
            />
          )}
        </div>
      </div>

      {searchOpen && (
        <div className="dialog-backdrop" onClick={() => setSearchOpen(false)}>
          <div className="dialog wide" onClick={(event) => event.stopPropagation()} role="dialog" aria-label="Search chats">
            <h2>Search chats</h2>
            <input className="input" autoFocus placeholder="Search conversation titles…"
              value={searchQuery} onChange={(event) => setSearchQuery(event.target.value)} />
            <div className="search-results">
              {searchResults.map((session) => (
                <button key={session.id} type="button" className="search-result"
                  onClick={() => { setSearchOpen(false); openSession(session) }}>
                  <span className="sr-title">{session.title || 'Untitled'}</span>
                  <span className="sr-sub">
                    {[session.model, session.updated_at ? new Date(session.updated_at).toLocaleDateString() : '',
                      session.project_id ? 'in project' : ''].filter(Boolean).join(' · ')}
                  </span>
                </button>
              ))}
              {searchResults.length === 0 && <p className="muted" style={{ padding: '8px 10px' }}>No matching chats.</p>}
            </div>
          </div>
        </div>
      )}

      {settingsOpen && (
        <SettingsPage
          initialSection={settingsSection}
          onClose={() => { setSettingsOpen(false); setEndpoints(loadEndpoints()); refreshSkills(); refreshMcpCount() }}
          onChanged={() => { setEndpoints(loadEndpoints()); refreshSkills(); refreshMcpCount() }}
          user={user}
          onSignIn={() => setAuthOpen(true)}
          onSignOut={signOut}
          prefs={prefs}
          onPrefsChange={(next) => { setPrefs(next); savePrefs(next) }}
        />
      )}

      {authOpen && (
        <AuthModal
          onClose={() => setAuthOpen(false)}
          onAuthed={(authedUser) => { setUser(authedUser); refreshAll() }}
        />
      )}

      {viewerImage && (
        <ImageViewer image={viewerImage} onClose={() => setViewerImage(null)} />
      )}
    </div>
  )
}

