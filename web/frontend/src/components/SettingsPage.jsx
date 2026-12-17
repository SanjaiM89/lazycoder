'use client'

import { useCallback, useEffect, useState } from 'react'
import {
  apiFetch, loadEndpoints, saveEndpoints, downloadText,
} from '../lib/api'
import { BUILTIN_GROUPS, BUILTIN_SAMPLES, CONNECTOR_CATALOG, CONNECTOR_CATEGORIES } from '../lib/connectors'

// Claude-style settings: full-page surface, searchable section nav on the
// left, one section on the right. Charcoal + violet LazyCoder theme.
// Sections: Account, General, Models & keys (BYOK endpoints), Connectors
// (MCP servers), Skills, Memory (Neo4j-backed), Data controls, About.
const SECTIONS = [
  { id: 'account', label: 'Account', icon: '◉' },
  { id: 'general', label: 'General', icon: '☰' },
  { id: 'models', label: 'Models & keys', icon: '⚙' },
  { id: 'connectors', label: 'Connectors', icon: '⌘' },
  { id: 'skills', label: 'Skills', icon: '✦' },
  { id: 'memory', label: 'Memory', icon: '◈' },
  { id: 'data', label: 'Data controls', icon: '⛨' },
  { id: 'about', label: 'About', icon: 'ⓘ' },
]

function Toggle({ checked, onChange, label }) {
  return (
    <button type="button" role="switch" aria-checked={!!checked} aria-label={label}
      onClick={() => onChange(!checked)} className={'toggle' + (checked ? ' on' : '')}>
      <span className="knob" />
    </button>
  )
}

function Row({ title, description, children }) {
  return (
    <div className="setting-row">
      <div className="setting-copy">
        <div className="setting-title">{title}</div>
        {description && <div className="setting-desc">{description}</div>}
      </div>
      {children}
    </div>
  )
}

function parseSkillFile(text) {
  const match = text.match(/^---\s*\n([\s\S]*?)\n---\s*\n?([\s\S]*)$/)
  if (!match) return { name: '', description: '', body: text }
  const fields = {}
  for (const line of match[1].split('\n')) {
    const pair = line.match(/^([A-Za-z_-]+):\s*(.*)$/)
    if (pair) fields[pair[1].toLowerCase()] = pair[2].trim().replace(/^["']|["']$/g, '')
  }
  return { name: fields.name || '', description: fields.description || '', body: match[2] }
}

export default function SettingsPage({
  initialSection = 'models', onClose, onChanged, user, onSignIn, onSignOut, prefs, onPrefsChange,
}) {
  const [section, setSection] = useState(initialSection)
  const [search, setSearch] = useState('')
  const [health, setHealth] = useState(null)
  const [endpoints, setEndpoints] = useState([])
  const [skills, setSkills] = useState([])
  const [mcpServers, setMcpServers] = useState([])
  const [mcpTools, setMcpTools] = useState([])
  const [mcpErrors, setMcpErrors] = useState([])
  const [facts, setFacts] = useState([])
  const [memoryBackend, setMemoryBackend] = useState('sql')
  const [newFact, setNewFact] = useState('')
  const [status, setStatus] = useState('')
  const [skillForm, setSkillForm] = useState({ name: '', description: '', body: '' })
  const [skillImport, setSkillImport] = useState('')
  const [mcpForm, setMcpForm] = useState({ name: '', transport: 'stdio', command: '', args: '', url: '', env: '' })
  const [editingMcpId, setEditingMcpId] = useState('')
  const [directoryQuery, setDirectoryQuery] = useState('')
  const [directoryCategory, setDirectoryCategory] = useState('All')
  const [expandedCard, setExpandedCard] = useState('')
  const [cardFields, setCardFields] = useState({})
  const [builtinTools, setBuiltinTools] = useState([])
  const [builtinResults, setBuiltinResults] = useState({})
  const [endpointModels, setEndpointModels] = useState({})

  useEffect(() => { setEndpoints(loadEndpoints()) }, [])
  useEffect(() => { setSection(initialSection) }, [initialSection])

  const refreshData = useCallback(async () => {
    const [healthResult, skillsResult, mcpResult, memoryResult] = await Promise.allSettled([
      apiFetch('/api/health'),
      apiFetch('/api/skills'),
      apiFetch('/api/mcp/servers'),
      apiFetch('/api/memory'),
    ])
    if (healthResult.status === 'fulfilled') setHealth(healthResult.value)
    if (skillsResult.status === 'fulfilled') setSkills(skillsResult.value || [])
    if (mcpResult.status === 'fulfilled') setMcpServers(mcpResult.value || [])
    if (memoryResult.status === 'fulfilled') {
      setFacts(memoryResult.value.facts || [])
      setMemoryBackend(memoryResult.value.backend || 'sql')
    }
  }, [])

  useEffect(() => { refreshData() }, [refreshData])

  useEffect(() => {
    const onKey = (event) => { if (event.key === 'Escape' && onClose) onClose() }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [onClose])

  const notify = () => { saveEndpoints(endpoints); onChanged?.() }
  const updateEndpoints = (next) => { setEndpoints(next); saveEndpoints(next); onChanged?.() }

  const testEndpoint = async (endpoint) => {
    setStatus(`Fetching models from ${endpoint.name || endpoint.baseUrl}…`)
    try {
      const result = await apiFetch('/api/endpoint/models', {
        method: 'POST',
        body: JSON.stringify({ baseUrl: endpoint.baseUrl, apiKey: endpoint.apiKey }),
      })
      setEndpointModels((current) => ({ ...current, [endpoint.id]: result.models || [] }))
      setStatus(`Found ${(result.models || []).length} models at ${endpoint.baseUrl}`)
    } catch (error) {
      setStatus(`Could not reach endpoint: ${error.message}`)
    }
  }

  const saveSkill = async () => {
    if (!skillForm.name.trim() || !skillForm.body.trim()) return
    await apiFetch('/api/skills', { method: 'POST', body: JSON.stringify(skillForm) })
    setSkillForm({ name: '', description: '', body: '' })
    setStatus(`Skill “${skillForm.name}” saved.`)
    await refreshData()
    onChanged?.()
  }

  const saveMcp = async () => {
    let env = {}
    if (mcpForm.env.trim()) {
      try { env = JSON.parse(mcpForm.env) } catch { setStatus('Env must be valid JSON.'); return }
    }
    const payload = {
      ...(editingMcpId ? { id: editingMcpId } : {}),
      name: mcpForm.name.trim(),
      transport: mcpForm.transport,
      command: mcpForm.transport === 'stdio' ? mcpForm.command.trim() : '',
      args: mcpForm.transport === 'stdio'
        ? mcpForm.args.split(/\s+/).filter(Boolean) : [],
      url: mcpForm.transport === 'http' ? mcpForm.url.trim() : '',
      env,
      enabled: true,
    }
    if (!payload.name) return
    await apiFetch('/api/mcp/servers', { method: 'POST', body: JSON.stringify(payload) })
    setMcpForm({ name: '', transport: 'stdio', command: '', args: '', url: '', env: '' })
    setEditingMcpId('')
    setStatus(`Connector “${payload.name}” saved. Refresh tools to connect.`)
    await refreshData()
    onChanged?.()
  }

  const refreshMcpTools = async () => {
    setStatus('Connecting to MCP servers…')
    try {
      const result = await apiFetch('/api/mcp/tools')
      setMcpTools(result.tools || [])
      setMcpErrors(result.errors || [])
      setStatus(result.tools?.length ? `${result.tools.length} MCP tools available.` : 'No MCP tools responded.')
    } catch (error) {
      setStatus(error.message)
    }
    onChanged?.()
  }

  const exportAllChats = async () => {
    const list = await apiFetch('/api/sessions?limit=200')
    const detailed = []
    for (const session of list || []) {
      try { detailed.push(await apiFetch(`/api/sessions/${session.id}`)) } catch { detailed.push(session) }
    }
    downloadText(JSON.stringify(detailed, null, 2), 'lazycoder-chats.json', 'application/json')
    setStatus(`Exported ${detailed.length} chats.`)
  }

  const deleteAllChats = async () => {
    const list = await apiFetch('/api/sessions?limit=500')
    for (const session of list || [])
      await apiFetch(`/api/sessions/${session.id}`, { method: 'DELETE' }).catch(() => {})
    setStatus('All chats deleted.')
    onChanged?.()
  }

const enabledBuiltinGroups = prefs.builtins || BUILTIN_GROUPS.map((group) => group.id)
  const toggleBuiltinGroup = (groupId, on) => {
    const next = on ? [...new Set([...enabledBuiltinGroups, groupId])] : enabledBuiltinGroups.filter((entry) => entry !== groupId)
    onPrefsChange?.({ ...prefs, builtins: next })
  }

  const loadBuiltinTools = useCallback(async () => {
    try {
      const result = await apiFetch('/api/mcp/builtins')
      setBuiltinTools(result.tools || [])
    } catch { setBuiltinTools([]) }
  }, [])
  useEffect(() => { loadBuiltinTools() }, [loadBuiltinTools])

  const testBuiltin = async (qualifiedName) => {
    const shortName = qualifiedName.replace(/^lazy__/, '')
    setBuiltinResults((current) => ({ ...current, [qualifiedName]: 'Running…' }))
    try {
      const result = await apiFetch('/api/mcp/builtins/call', {
        method: 'POST',
        body: JSON.stringify({ name: qualifiedName, arguments: BUILTIN_SAMPLES[shortName] || {} }),
      })
      setBuiltinResults((current) => ({ ...current, [qualifiedName]: result.output || '(no output)' }))
    } catch (error) {
      setBuiltinResults((current) => ({ ...current, [qualifiedName]: `Error: ${error.message}` }))
    }
  }

  const connectCatalogEntry = async (entry) => {
    const values = cardFields[entry.id] || {}
    const env = {}
    const args = (entry.args || []).map((arg) => {
      if (arg === '{DIR}') return values.dir || ''
      if (arg === '{DSN}') return values.dsn || ''
      return arg
    })
    for (const field of entry.fields || []) {
      if (field.into === 'env' && values[field.key]) env[field.key] = values[field.key]
    }
    const missing = (entry.fields || []).find((field) => field.required && !String(values[field.key] || '').trim())
    if (missing) { setStatus(`“${entry.name}” needs: ${missing.label}`); return }
    const payload = entry.type === 'stdio'
      ? { name: entry.name, transport: 'stdio', command: entry.command, args, env, enabled: true }
      : { name: entry.name, transport: 'http', url: String(values.url || entry.url || '').trim(), env, enabled: true }
    if (entry.type !== 'stdio' && !payload.url) { setStatus(`“${entry.name}” needs its MCP endpoint URL.`); return }
    try {
      await apiFetch('/api/mcp/servers', { method: 'POST', body: JSON.stringify(payload) })
      setExpandedCard('')
      setStatus(`Connected “${entry.name}”. Refresh tools to load its tools.`)
      await refreshData()
      onChanged?.()
    } catch (error) {
      setStatus(error.message)
    }
  }

  const visibleSections =  SECTIONS.filter((entry) =>
    !search || entry.label.toLowerCase().includes(search.toLowerCase()))

  return (
    <div className="settings-page" role="dialog" aria-label="Settings">
      <aside className="settings-nav">
        <div className="settings-nav-head">
          {onClose ? (
            <button type="button" className="icon-btn" onClick={onClose} aria-label="Back to chat">←</button>
          ) : (
            <a className="icon-btn settings-back-link" href="/" aria-label="Back to chat">←</a>
          )}
          <span className="settings-nav-title">Settings</span>
        </div>
        <input className="settings-search" placeholder="Search settings" value={search}
          onChange={(event) => setSearch(event.target.value)} aria-label="Search settings" />
        <nav>
          {visibleSections.map((entry) => (
            <button key={entry.id} type="button"
              className={'settings-nav-item' + (section === entry.id ? ' active' : '')}
              onClick={() => setSection(entry.id)}>
              <span className="nav-icon" aria-hidden="true">{entry.icon}</span> {entry.label}
            </button>
          ))}
        </nav>
        <div className="settings-nav-foot">
          <span className="brand-mark small" aria-hidden="true" /> LazyCoder Web
        </div>
      </aside>

      <main className="settings-content">
        {status && <div className="settings-status" role="status">{status}</div>}

        {section === 'account' && (
          <>
            <h3>Account</h3>
            <p className="muted">Your chats, skills and memory are scoped to this account.</p>
            <Row title="Signed in as" description={user ? (user.name || user.email) : 'Guest workspace (this browser only)'}>
              {user
                ? <button type="button" className="chip" onClick={onSignOut}>Sign out</button>
                : <button type="button" className="btn-primary small" onClick={onSignIn}>Sign in</button>}
            </Row>
            <Row title="Plan" description="LazyCoder models are included through our proxy.">
              <span className="chip">LazyCoder Web</span>
            </Row>
            <Row title="Bring-your-own-key endpoints" description="Keys are stored only in this browser and sent per request. They are never saved to the server database.">
              <span className="chip">{endpoints.length} configured</span>
            </Row>
          </>
        )}

        {section === 'general' && (
          <>
            <h3>General</h3>
            <Row title="Theme" description="Charcoal + violet, matching the desktop app and website.">
              <span className="chip">Quantum dark</span>
            </Row>
            <Row title="Send with Enter" description="Off: send with Ctrl+Enter, Enter inserts a new line.">
              <Toggle label="Send with Enter" checked={prefs.enterToSend !== false}
                onChange={(value) => onPrefsChange?.({ ...prefs, enterToSend: value })} />
            </Row>
            <Row title="Animations" description="Smooth transitions in chat, menus and panes.">
              <Toggle label="Animations" checked={prefs.animations !== false}
                onChange={(value) => onPrefsChange?.({ ...prefs, animations: value })} />
            </Row>
          </>
        )}

        {section === 'models' && (
          <>
            <h3>Models &amp; keys</h3>
            <p className="muted">
              Included LazyCoder models (Muse Ember 1.1, SubQ Savant 1.4) run through our proxy.
              Add any OpenAI-compatible endpoint to use your own key — OpenCode and Antigravity
              models are picked from the composer model menu.
            </p>
            <div className="endpoint-card">
              <div className="endpoint-head"><strong>LazyCoder Models</strong><span className="chip primary">∞ Unlimited</span></div>
              <p className="muted small">Muse Ember 1.1 · SubQ Savant 1.4 — served by our proxy. Sign in may be required by the proxy.</p>
            </div>

            {endpoints.map((endpoint) => (
              <div key={endpoint.id} className="endpoint-card">
                <div className="endpoint-head">
                  <label className="endpoint-default">
                    <input type="radio" name="default-endpoint" checked={!!endpoint.useDefault}
                      onChange={() => updateEndpoints(endpoints.map((entry) => ({ ...entry, useDefault: entry.id === endpoint.id })))} />
                    <strong>{endpoint.name || endpoint.baseUrl}</strong>
                  </label>
                  <button type="button" className="chip danger-chip"
                    onClick={() => updateEndpoints(endpoints.filter((entry) => entry.id !== endpoint.id))}>Remove</button>
                </div>
                <div className="field">
                  <label>Name</label>
                  <input className="input" value={endpoint.name || ''}
                    onChange={(event) => setEndpoints(endpoints.map((entry) => entry.id === endpoint.id ? { ...entry, name: event.target.value } : entry))}
                    onBlur={notify} placeholder="My endpoint" />
                </div>
                <div className="field">
                  <label>Base URL</label>
                  <input className="input mono" value={endpoint.baseUrl || ''}
                    onChange={(event) => setEndpoints(endpoints.map((entry) => entry.id === endpoint.id ? { ...entry, baseUrl: event.target.value } : entry))}
                    onBlur={notify} placeholder="https://api.example.com/v1" />
                </div>
                <div className="field">
                  <label>API key</label>
                  <input className="input mono" type="password" value={endpoint.apiKey || ''}
                    onChange={(event) => setEndpoints(endpoints.map((entry) => entry.id === endpoint.id ? { ...entry, apiKey: event.target.value } : entry))}
                    onBlur={notify} placeholder="sk-…" autoComplete="off" />
                </div>
                <div className="field">
                  <label>Model</label>
                  <div className="inline-row">
                    <input className="input mono" value={endpoint.model || ''} list={`models-${endpoint.id}`}
                      onChange={(event) => setEndpoints(endpoints.map((entry) => entry.id === endpoint.id ? { ...entry, model: event.target.value } : entry))}
                      onBlur={notify} placeholder="model-id" />
                    <datalist id={`models-${endpoint.id}`}>
                      {(endpointModels[endpoint.id] || []).map((model) => <option key={model} value={model} />)}
                    </datalist>
                    <button type="button" className="chip" onClick={() => testEndpoint(endpoint)}>Fetch models</button>
                  </div>
                </div>
              </div>
            ))}

            <button type="button" className="btn-secondary" onClick={() => updateEndpoints([
              ...endpoints,
              { id: `ep-${Date.now()}`, name: '', baseUrl: '', apiKey: '', model: '', useDefault: endpoints.length === 0 },
            ])}>＋ Add endpoint</button>
            <p className="muted small">Tip: fill in Base URL + key, click Fetch models, then pick a model — it appears in the composer’s Custom Endpoint group.</p>
          </>
        )}

        {section === 'connectors' && (
          <>
            <h3>Connectors</h3>
            <p className="muted">
              Connectors give LazyCoder tools in your apps — files, databases, search,
              browsers, issue trackers and more. <strong>Built-in</strong> tools run inside
              LazyCoder itself (nothing to install). Directory entries install official
              MCP servers or connect to vendor-hosted endpoints. Enabled tools are offered
              to models during chat and their calls appear as activity above the reply.
            </p>

            <h4>Built-in tools</h4>
            {BUILTIN_GROUPS.map((group) => {
              const tools = builtinTools.filter((tool) => tool.group === group.id)
              const enabled = enabledBuiltinGroups.includes(group.id)
              return (
                <div key={group.id} className="builtin-group">
                  <div className="setting-row">
                    <div className="setting-copy">
                      <div className="setting-title"><span className="nav-icon" aria-hidden="true">{group.icon}</span> {group.label}
                        <span className="chip mono">{tools.length} tools</span></div>
                      <div className="setting-desc">{group.description}</div>
                    </div>
                    <Toggle label={`Enable built-in ${group.label}`} checked={enabled}
                      onChange={(value) => toggleBuiltinGroup(group.id, value)} />
                  </div>
                  {enabled && tools.map((tool) => (
                    <div key={tool.qualified_name} className="builtin-tool-row">
                      <span className="mono tool-qualified">{tool.qualified_name}</span>
                      <span className="builtin-tool-desc">{tool.description}</span>
                      <button type="button" className="chip" onClick={() => testBuiltin(tool.qualified_name)}>Test</button>
                      {builtinResults[tool.qualified_name] && (
                        <pre className="builtin-test-output">{builtinResults[tool.qualified_name]}</pre>
                      )}
                    </div>
                  ))}
                </div>
              )
            })}

            <h4>Directory</h4>
            <p className="muted small">
              Modelled on Claude’s Connectors directory. “Claude-hosted OAuth” cards (Google
              Drive, Gmail, Slack…) connect on Claude through Anthropic’s OAuth apps — here
              you paste the vendor’s own MCP endpoint (or an npx/uvx server) to connect the
              same service to LazyCoder.
            </p>
            <div className="field">
              <input className="input" placeholder="Search connectors…" value={directoryQuery}
                onChange={(event) => setDirectoryQuery(event.target.value)} aria-label="Search connectors" />
            </div>
            <div className="category-chips">
              {CONNECTOR_CATEGORIES.map((category) => (
                <button key={category} type="button"
                  className={'chip' + (directoryCategory === category ? ' primary' : '')}
                  onClick={() => setDirectoryCategory(category)}>{category}</button>
              ))}
            </div>
            <div className="connector-grid">
              {CONNECTOR_CATALOG
                .filter((entry) => directoryCategory === 'All' || entry.category === directoryCategory)
                .filter((entry) => !directoryQuery || (entry.name + ' ' + entry.vendor + ' ' + entry.description).toLowerCase().includes(directoryQuery.toLowerCase()))
                .map((entry) => {
                  const installed = mcpServers.find((server) => server.name === entry.name)
                  const expanded = expandedCard === entry.id
                  const values = cardFields[entry.id] || {}
                  const setValue = (key, value) => setCardFields((current) => ({ ...current, [entry.id]: { ...(current[entry.id] || {}), [key]: value } }))
                  return (
                    <div key={entry.id} className="connector-card">
                      <div className="connector-card-head">
                        <span className="connector-avatar" aria-hidden="true">{entry.name.charAt(0)}</span>
                        <div className="connector-card-titles">
                          <div className="connector-name">{entry.name}</div>
                          <div className="connector-vendor">{entry.vendor} · {entry.category}</div>
                        </div>
                        <span className={'badge badge-' + entry.type}>
                          {entry.type === 'stdio' ? 'Local MCP' : entry.type === 'remote' ? 'Remote' : 'Claude OAuth'}
                        </span>
                      </div>
                      <p className="connector-desc">{entry.description}</p>
                      {installed ? (
                        <div className="connector-foot">
                          <span className="connector-added">✓ Added</span>
                          <button type="button" className="chip" onClick={() => {
                            setEditingMcpId(installed.id)
                            setMcpForm({
                              name: installed.name, transport: installed.transport,
                              command: installed.command || '', args: (installed.args || []).join(' '),
                              url: installed.url || '', env: JSON.stringify(installed.env || {}),
                            })
                            document.querySelector('.connector-custom-form')?.scrollIntoView({ behavior: 'smooth' })
                          }}>Configure</button>
                        </div>
                      ) : (
                        <div className="connector-foot">
                          <button type="button" className="btn-primary small"
                            onClick={() => setExpandedCard(expanded ? '' : entry.id)}>
                            {entry.type === 'oauth' ? 'Connect with endpoint' : 'Connect'}
                          </button>
                          {entry.type === 'stdio' && <span className="connector-hint mono">{entry.command} {(entry.args || []).join(' ')}</span>}
                          {entry.type === 'remote' && <span className="connector-hint mono">{entry.url}</span>}
                        </div>
                      )}
                      {expanded && !installed && (
                        <form className="connector-fields" onSubmit={(event) => { event.preventDefault(); connectCatalogEntry(entry) }}>
                          {(entry.fields || []).map((field) => (
                            <div key={field.key} className="field">
                              <label>{field.label}{field.required ? ' *' : ''}</label>
                              <input className="input mono" type={field.into === 'env' ? 'password' : 'text'}
                                value={values[field.key] || ''} placeholder={field.placeholder}
                                onChange={(event) => setValue(field.key, event.target.value)} />
                            </div>
                          ))}
                          {(entry.type === 'remote' || entry.type === 'oauth') && (
                            <div className="field">
                              <label>MCP endpoint URL *</label>
                              <input className="input mono" value={values.url ?? (entry.url || '')}
                                placeholder="https://…/mcp"
                                onChange={(event) => setValue('url', event.target.value)} />
                            </div>
                          )}
                          <button type="submit" className="btn-primary small">Connect {entry.name}</button>
                        </form>
                      )}
                    </div>
                  )
                })}
            </div>

            <h4>Your connectors</h4>
            {mcpServers.length === 0 && <p className="muted">No custom connectors yet — add one from the directory above or below.</p>}
            {mcpServers.map((server) => (
              <div key={server.id} className="setting-row">
                <div className="setting-copy">
                  <div className="setting-title">{server.name} <span className="chip mono">{server.transport}</span></div>
                  <div className="setting-desc mono">{server.transport === 'http' ? server.url : `${server.command} ${(server.args || []).join(' ')}`}</div>
                </div>
                <Toggle label={`Enable ${server.name}`} checked={server.enabled !== false}
                  onChange={async (value) => {
                    await apiFetch('/api/mcp/servers', { method: 'POST', body: JSON.stringify({ ...server, enabled: value }) })
                    await refreshData(); onChanged?.()
                  }} />
                <button type="button" className="chip danger-chip" onClick={async () => {
                  await apiFetch(`/api/mcp/servers?id=${encodeURIComponent(server.id)}`, { method: 'DELETE' })
                  await refreshData(); onChanged?.()
                }}>Remove</button>
              </div>
            ))}

            <div className="connector-custom-form">
              <h4>{editingMcpId ? 'Edit connector' : 'Add a custom connector'}</h4>
              <div className="field"><label>Name</label>
                <input className="input" value={mcpForm.name} placeholder="e.g. filesystem"
                  onChange={(event) => setMcpForm({ ...mcpForm, name: event.target.value })} /></div>
              <div className="field"><label>Transport</label>
                <select className="input select" value={mcpForm.transport}
                  onChange={(event) => setMcpForm({ ...mcpForm, transport: event.target.value })}>
                  <option value="stdio">stdio (local command)</option>
                  <option value="http">HTTP (Streamable HTTP URL)</option>
                </select></div>
              {mcpForm.transport === 'stdio' ? (
                <>
                  <div className="field"><label>Command</label>
                    <input className="input mono" value={mcpForm.command} placeholder="npx -y @modelcontextprotocol/server-filesystem"
                      onChange={(event) => setMcpForm({ ...mcpForm, command: event.target.value })} /></div>
                  <div className="field"><label>Arguments (space separated)</label>
                    <input className="input mono" value={mcpForm.args} placeholder="/path/to/serve"
                      onChange={(event) => setMcpForm({ ...mcpForm, args: event.target.value })} /></div>
                </>
              ) : (
                <div className="field"><label>Server URL</label>
                  <input className="input mono" value={mcpForm.url} placeholder="http://127.0.0.1:8080/mcp"
                    onChange={(event) => setMcpForm({ ...mcpForm, url: event.target.value })} /></div>
              )}
              <div className="field"><label>Environment (JSON, optional)</label>
                <input className="input mono" value={mcpForm.env} placeholder='{"API_KEY":"…"}'
                  onChange={(event) => setMcpForm({ ...mcpForm, env: event.target.value })} /></div>
              <div className="inline-row">
                <button type="button" className="btn-primary" onClick={saveMcp}>{editingMcpId ? 'Save changes' : 'Add connector'}</button>
                {editingMcpId && (
                  <button type="button" className="btn-secondary" onClick={() => { setEditingMcpId(''); setMcpForm({ name: '', transport: 'stdio', command: '', args: '', url: '', env: '' }) }}>Cancel edit</button>
                )}
                <button type="button" className="btn-secondary" onClick={refreshMcpTools}>Refresh tools</button>
              </div>
            </div>
            {mcpErrors.length > 0 && <p className="form-error">{mcpErrors.join(' · ')}</p>}
            {mcpTools.length > 0 && (
              <div className="tool-list">
                <h4>Available tools ({mcpTools.length})</h4>
                {mcpTools.map((tool) => (
                  <div key={tool.qualified_name} className="setting-row compact">
                    <div className="setting-copy">
                      <div className="setting-title mono">{tool.qualified_name}</div>
                      <div className="setting-desc">{tool.description}</div>
                    </div>
                  </div>
                ))}
              </div>
            )}
          </>
        )}


        {section === 'skills' && (
          <>
            <h3>Skills</h3>
            <p className="muted">
              Reusable instructions, like SKILL.md in Claude Code. Enabled skills are offered
              in the composer (＋ menu and <code>/skill-name</code> slash command) and added
              to the model’s context when selected.
            </p>
            {skills.length === 0 && <p className="muted">No skills yet — add your first below.</p>}
            {skills.map((skill) => (
              <div key={skill.name} className="setting-row">
                <div className="setting-copy">
                  <div className="setting-title">✦ {skill.name}</div>
                  <div className="setting-desc">{skill.description || skill.body.slice(0, 140)}</div>
                </div>
                <button type="button" className="chip" onClick={() => setSkillForm(skill)}>Edit</button>
                <button type="button" className="chip danger-chip" onClick={async () => {
                  await apiFetch(`/api/skills?name=${encodeURIComponent(skill.name)}`, { method: 'DELETE' })
                  await refreshData(); onChanged?.()
                }}>Remove</button>
              </div>
            ))}
            <h4>{skillForm.name ? `Edit “${skillForm.name}”` : 'Add a skill'}</h4>
            <div className="field"><label>Name</label>
              <input className="input mono" value={skillForm.name} placeholder="sql-review"
                onChange={(event) => setSkillForm({ ...skillForm, name: event.target.value })} /></div>
            <div className="field"><label>Description (when should it be used?)</label>
              <input className="input" value={skillForm.description} placeholder="Review SQL for slow queries…"
                onChange={(event) => setSkillForm({ ...skillForm, description: event.target.value })} /></div>
            <div className="field"><label>Instructions</label>
              <textarea className="input skill-body" rows={6} value={skillForm.body}
                placeholder="Step-by-step instructions the model follows when this skill is on…"
                onChange={(event) => setSkillForm({ ...skillForm, body: event.target.value })} /></div>
            <div className="inline-row">
              <button type="button" className="btn-primary" onClick={saveSkill}
                disabled={!skillForm.name.trim() || !skillForm.body.trim()}>Save skill</button>
              {skillForm.name && (
                <button type="button" className="btn-secondary" onClick={() => setSkillForm({ name: '', description: '', body: '' })}>Cancel edit</button>
              )}
            </div>
            <h4>Import a SKILL.md</h4>
            <div className="field">
              <textarea className="input skill-body" rows={5} value={skillImport}
                placeholder={"Paste a SKILL.md file (--- frontmatter with name/description + body)…"}
                onChange={(event) => setSkillImport(event.target.value)} />
            </div>
            <button type="button" className="btn-secondary" onClick={() => {
              const parsed = parseSkillFile(skillImport)
              if (!parsed.name) { setStatus('SKILL.md needs a name: in its frontmatter.'); return }
              setSkillForm(parsed); setSkillImport(''); setStatus(`Imported “${parsed.name}” — review and save.`)
            }}>Parse import</button>
          </>
        )}

        {section === 'memory' && (
          <>
            <h3>Memory</h3>
            <p className="muted">
              LazyCoder remembers useful facts about you across chats in its memory graph
              ({memoryBackend === 'neo4j' ? 'Neo4j' : 'SQL fallback — set LAZYCODER_WEB_NEO4J_URL/_AUTH to use Neo4j'}).
              Facts are scoped to your account only.
            </p>
            <Row title="Generate memory from chats" description="Explicit “remember …” messages and simple facts about you are saved.">
              <Toggle label="Generate memory from chats" checked={prefs.memoryGenerate !== false}
                onChange={(value) => onPrefsChange?.({ ...prefs, memoryGenerate: value })} />
            </Row>
            <Row title="Use memory in new chats" description="Saved facts are included in the model context for new messages.">
              <Toggle label="Use memory in new chats" checked={prefs.memoryEnabled !== false}
                onChange={(value) => onPrefsChange?.({ ...prefs, memoryEnabled: value })} />
            </Row>
            <Row title="Include sensitive topics" description="Allow saving details about sensitive topics.">
              <Toggle label="Include sensitive topics" checked={!!prefs.memorySensitive}
                onChange={(value) => onPrefsChange?.({ ...prefs, memorySensitive: value })} />
            </Row>
            <h4>Saved facts ({facts.length})</h4>
            {facts.length === 0 && <p className="muted">Nothing remembered yet. Try: “remember that I prefer dark mode and short answers.”</p>}
            {facts.map((fact, index) => (
              <div key={index} className="setting-row compact">
                <div className="setting-copy"><div className="setting-desc fact-text">{fact}</div></div>
                <button type="button" className="chip danger-chip" onClick={async () => {
                  await apiFetch('/api/memory', { method: 'DELETE', body: JSON.stringify({ fact }) })
                  await refreshData()
                }}>Forget</button>
              </div>
            ))}
            <div className="inline-row">
              <input className="input grow" value={newFact} placeholder="Add a fact to remember…"
                onChange={(event) => setNewFact(event.target.value)}
                onKeyDown={async (event) => {
                  if (event.key === 'Enter' && newFact.trim()) {
                    await apiFetch('/api/memory', { method: 'POST', body: JSON.stringify({ fact: newFact.trim() }) })
                    setNewFact(''); await refreshData()
                  }
                }} />
              <button type="button" className="btn-primary" onClick={async () => {
                if (!newFact.trim()) return
                await apiFetch('/api/memory', { method: 'POST', body: JSON.stringify({ fact: newFact.trim() }) })
                setNewFact(''); await refreshData()
              }}>Remember</button>
            </div>
            {facts.length > 0 && (
              <button type="button" className="chip danger-chip" onClick={async () => {
                await apiFetch('/api/memory?all=1', { method: 'DELETE' })
                await refreshData(); setStatus('All memory cleared.')
              }}>Clear all memory</button>
            )}
          </>
        )}

        {section === 'data' && (
          <>
            <h3>Data controls</h3>
            <Row title="Export all chats" description="Download every conversation (with messages) as JSON.">
              <button type="button" className="chip" onClick={exportAllChats}>Export</button>
            </Row>
            <Row title="Delete all chats" description="Permanently removes your conversations from the server database. This cannot be undone.">
              <button type="button" className="chip danger-chip" onClick={deleteAllChats}>Delete all</button>
            </Row>
            <Row title="Endpoint keys" description="Stored only in this browser. Clearing site data removes them.">
              <span className="chip">{endpoints.length} saved locally</span>
            </Row>
          </>
        )}

        {section === 'about' && (
          <>
            <h3>About</h3>
            <Row title="LazyCoder Web" description="Next.js front-end · C++ backend · Postgres (lazycoderweb) + Neo4j memory">
              <span className="chip mono">{health?.version || '0.2.0'}</span>
            </Row>
            <Row title="Chat database" description={health?.storage?.database || '—'}>
              <span className={'status-dot ' + (health?.storage?.sql_ready ? 'ok' : 'bad')} />
              <span className="chip mono">{health?.storage?.driver || 'checking…'}</span>
            </Row>
            <Row title="Memory graph (Neo4j)" description={health?.storage?.neo4j ? 'Connected — facts stored in Neo4j' : 'Not configured — facts fall back to SQL'}>
              <span className={'status-dot ' + (health?.storage?.neo4j ? 'ok' : 'warn')} />
            </Row>
            <Row title="Backend" description={health?.ok ? 'Healthy' : 'Unreachable — start web/backend'}>
              <span className={'status-dot ' + (health?.ok ? 'ok' : 'bad')} />
            </Row>
            <button type="button" className="chip" onClick={refreshData}>Refresh status</button>
          </>
        )}
      </main>
    </div>
  )
}
