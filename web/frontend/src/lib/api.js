// API + local preference helpers shared by the chat page and settings.
// BYO endpoint keys are stored ONLY in this browser (localStorage) and sent
// per-request as headers; they are never written to the server database.
const TOKEN_KEY = 'lazycoder-web-token'
const USER_KEY = 'lazycoder-web-user'
const ENDPOINTS_KEY = 'lazycoder-web-endpoints'
const PREFS_KEY = 'lazycoder-web-prefs'

export function getToken() {
  try { return localStorage.getItem(TOKEN_KEY) || '' } catch { return '' }
}
export function setToken(token, user) {
  try {
    if (token) localStorage.setItem(TOKEN_KEY, token)
    else localStorage.removeItem(TOKEN_KEY)
    if (user) localStorage.setItem(USER_KEY, JSON.stringify(user))
    else localStorage.removeItem(USER_KEY)
  } catch { /* private mode */ }
}
export function getStoredUser() {
  try { return JSON.parse(localStorage.getItem(USER_KEY) || 'null') } catch { return null }
}

export function authHeaders(extra = {}) {
  const token = getToken()
  return token ? { ...extra, 'x-lazycoder-user-token': token } : extra
}

export async function apiFetch(path, options = {}) {
  const response = await fetch(path, {
    ...options,
    headers: authHeaders({ 'Content-Type': 'application/json', ...(options.headers || {}) }),
  })
  const text = await response.text()
  let data = null
  try { data = text ? JSON.parse(text) : null } catch { data = text }
  if (!response.ok) {
    const message = (data && data.error) || `Request failed (${response.status})`
    const error = new Error(message)
    error.status = response.status
    error.data = data
    throw error
  }
  return data
}

// BYO endpoints: [{id,name,baseUrl,apiKey,model}] — default is the first/useDefault.
export function loadEndpoints() {
  try {
    const parsed = JSON.parse(localStorage.getItem(ENDPOINTS_KEY) || '[]')
    return Array.isArray(parsed) ? parsed : []
  } catch { return [] }
}
export function saveEndpoints(endpoints) {
  try { localStorage.setItem(ENDPOINTS_KEY, JSON.stringify(endpoints)) } catch { /* ignore */ }
}
export function defaultEndpoint(endpoints) {
  return endpoints.find((entry) => entry.useDefault) || endpoints[0] || null
}

export const DEFAULT_PREFS = {
  animations: true,
  enterToSend: true,
  memoryEnabled: true,
  memoryGenerate: true,
  memorySensitive: false,
  sidebarOpen: true,
  builtins: null, // null = all built-in groups enabled
}
export function loadPrefs() {
  try { return { ...DEFAULT_PREFS, ...JSON.parse(localStorage.getItem(PREFS_KEY) || '{}') } } catch { return DEFAULT_PREFS }
}
export function savePrefs(prefs) {
  try { localStorage.setItem(PREFS_KEY, JSON.stringify(prefs)) } catch { /* ignore */ }
}

// URL for a stored file (uploaded attachment or generated workspace file).
export function fileUrl(id, download = false) {
  return `/api/files/${encodeURIComponent(id)}${download ? '?download=1' : ''}`
}

export async function fileBlob(id) {
  const response = await fetch(fileUrl(id))
  if (!response.ok) throw new Error(`File failed (${response.status})`)
  return response.blob()
}

// POST a JSON document spec to the backend and return the rendered file blob.
export async function documentBlob(doc) {
  const response = await fetch('/api/documents', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(doc),
  })
  if (!response.ok) throw new Error(`Document failed (${response.status})`)
  return response.blob()
}

// POST a JSON document spec to the C++ backend and download the real file.
export async function downloadDocument(doc, fallbackName = 'document') {
  const response = await fetch('/api/documents', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(doc),
  })
  if (!response.ok) throw new Error(`Document failed (${response.status})`)
  const disposition = response.headers.get('Content-Disposition') || ''
  const match = disposition.match(/filename="([^"]+)"/)
  const blob = await response.blob()
  triggerDownload(blob, match ? match[1] : fallbackName)
}

export function triggerDownload(blob, name) {
  const url = URL.createObjectURL(blob)
  const anchor = document.createElement('a')
  anchor.href = url
  anchor.download = name
  document.body.appendChild(anchor)
  anchor.click()
  anchor.remove()
  setTimeout(() => URL.revokeObjectURL(url), 60_000)
}

export function downloadText(text, name, type = 'text/plain') {
  triggerDownload(new Blob([text], { type }), name)
}

export function fileToBase64(file) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader()
    reader.onload = () => {
      const result = String(reader.result || '')
      resolve(result.includes(',') ? result.slice(result.indexOf(',') + 1) : result)
    }
    reader.onerror = reject
    reader.readAsDataURL(file)
  })
}

// ```artifact {json}``` and legacy ```document {json}``` blocks.
export function extractArtifacts(text) {
  const artifacts = []
  const re = /```(artifact|document)\s*\n([\s\S]*?)```/g
  let match
  while ((match = re.exec(text))) {
    try {
      const parsed = JSON.parse(match[2])
      artifacts.push({
        kind: parsed.kind || 'md',
        title: parsed.title || 'Untitled',
        doc: parsed,
        raw: match[2],
      })
    } catch { /* malformed block stays visible as code */ }
  }
  return artifacts
}

export function stripArtifacts(text) {
  return text.replace(/```(artifact|document)\s*\n[\s\S]*?```/g, '').trimEnd()
}

export function greetingForHour(hour) {
  if (hour < 5) return 'Good night'
  if (hour < 12) return 'Good morning'
  if (hour < 18) return 'Good afternoon'
  return 'Good evening'
}
