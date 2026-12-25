'use client'

import { useMemo, useState } from 'react'
import { downloadText } from '../lib/api'
import LogoOrb from './LogoOrb'

// Claude-style sidebar: brand, New chat, search, Projects, grouped chat
// history (starred / today / previous 7 days / older) with per-chat actions,
// and the account footer that opens Settings / sign-in.
function groupLabel(iso) {
  if (!iso) return 'Previous 7 days'
  const then = new Date(iso)
  const now = new Date()
  const sameDay = then.toDateString() === now.toDateString()
  if (sameDay) return 'Today'
  const weekAgo = new Date(now.getTime() - 7 * 24 * 3600 * 1000)
  return then > weekAgo ? 'Previous 7 days' : 'Older'
}

export default function Sidebar({
  sessions, projects, activeId, projectFilter, user, hidden,
  onNewChat, onOpenSession, onDeleteSession, onRenameSession, onToggleStar,
  onSelectProject, onCreateProject, onDeleteProject,
  onOpenSettings, onOpenSearch, onSignIn, onSignOut,
}) {
  const [menuOpen, setMenuOpen] = useState(false)
  const [editingId, setEditingId] = useState(null)
  const [editTitle, setEditTitle] = useState('')
  const [newProject, setNewProject] = useState('')
  const [showProjectForm, setShowProjectForm] = useState(false)

  const groups = useMemo(() => {
    const map = new Map()
    for (const session of sessions) {
      const label = session.starred ? 'Starred' : groupLabel(session.updated_at || session.created_at || session.at)
      if (!map.has(label)) map.set(label, [])
      map.get(label).push(session)
    }
    const order = ['Starred', 'Today', 'Previous 7 days', 'Older']
    return order.filter((label) => map.has(label)).map((label) => ({ label, items: map.get(label) }))
  }, [sessions])

  const exportSession = (session) => {
    const lines = [`# ${session.title || 'Chat'}`, '']
    for (const message of session.messages || [])
      lines.push(`## ${message.role === 'user' ? 'You' : 'LazyCoder'}`, '', message.content || '', '')
    downloadText(lines.join('\n'), `${(session.title || 'chat').replace(/[^\w-]+/g, '-').toLowerCase()}.md`, 'text/markdown')
  }

  return (
    <aside className={'sidebar' + (hidden ? ' hidden' : '')} aria-label="Sidebar">
      <div className="brand">
        <LogoOrb size={22} />
        <span className="brand-name">LazyCoder</span>
        <span className="brand-pro">Web</span>
      </div>

      <button type="button" className="side-nav-item accent-hover" onClick={onNewChat}>
        <span className="nav-glyph" aria-hidden="true">✎</span> New chat
        <span className="nav-kbd">Ctrl+N</span>
      </button>
      <button type="button" className="side-nav-item" onClick={onOpenSearch}>
        <span className="nav-glyph" aria-hidden="true">⌕</span> Search chats
        <span className="nav-kbd">Ctrl+K</span>
      </button>

      <div className="side-label-row">
        <span className="side-label">Projects</span>
        <button type="button" className="side-mini-btn" aria-label="Create project"
          onClick={() => setShowProjectForm((value) => !value)}>＋</button>
      </div>
      {showProjectForm && (
        <form className="project-form" onSubmit={(event) => {
          event.preventDefault()
          if (!newProject.trim()) return
          onCreateProject(newProject.trim())
          setNewProject('')
          setShowProjectForm(false)
        }}>
          <input className="input small-input" placeholder="Project name" value={newProject}
            onChange={(event) => setNewProject(event.target.value)} autoFocus />
          <button type="submit" className="btn-primary small">Create</button>
        </form>
      )}
      <div className="side-projects">
        <button type="button"
          className={'side-item' + (!projectFilter ? ' active' : '')}
          onClick={() => onSelectProject(null)}>All chats</button>
        {projects.map((project) => (
          <div key={project.id} className="side-item-row">
            <button type="button"
              className={'side-item grow' + (projectFilter === project.id ? ' active' : '')}
              onClick={() => onSelectProject(project.id)}
              title={project.description || project.name}>
              <span className="nav-glyph" aria-hidden="true">▣</span> {project.name}
            </button>
            <button type="button" className="side-row-action" aria-label={`Delete project ${project.name}`}
              onClick={() => onDeleteProject(project.id)}>✕</button>
          </div>
        ))}
        {projects.length === 0 && <div className="side-empty">No projects yet</div>}
      </div>

      <div className="side-label">Chats</div>
      <div className="side-list">
        {groups.map((group) => (
          <div key={group.label}>
            <div className="side-group-label">{group.label}</div>
            {group.items.map((session) => (
              <div key={session.id} className={'side-item-row session-row' + (session.id === activeId ? ' active' : '')}>
                {editingId === session.id ? (
                  <form className="rename-form" onSubmit={(event) => {
                    event.preventDefault()
                    onRenameSession(session.id, editTitle.trim())
                    setEditingId(null)
                  }}>
                    <input className="input small-input" value={editTitle} autoFocus
                      onChange={(event) => setEditTitle(event.target.value)}
                      onBlur={() => setEditingId(null)} />
                  </form>
                ) : (
                  <>
                    <button type="button" className="side-item grow"
                      onClick={() => onOpenSession(session)} title={session.title || 'Untitled'}>
                      {session.starred && <span className="star-mark" aria-hidden="true">★</span>}
                      {session.title || 'Untitled'}
                      {session.message_count > 0 && (
                        <span className="side-count">{session.message_count}</span>
                      )}
                    </button>
                    <span className="side-actions">
                      <button type="button" title={session.starred ? 'Unstar' : 'Star'}
                        onClick={() => onToggleStar(session)}>{session.starred ? '★' : '☆'}</button>
                      <button type="button" title="Rename"
                        onClick={() => { setEditingId(session.id); setEditTitle(session.title || '') }}>✎</button>
                      <button type="button" title="Export as Markdown"
                        onClick={() => exportSession(session)}>⤓</button>
                      <button type="button" title="Delete chat"
                        onClick={() => onDeleteSession(session.id)}>✕</button>
                    </span>
                  </>
                )}
              </div>
            ))}
          </div>
        ))}
        {sessions.length === 0 && <div className="side-empty">No chats yet. Start a new one.</div>}
      </div>

      <div className="side-foot-wrap">
        {menuOpen && (
          <div className="side-user-menu" role="menu">
            <button type="button" role="menuitem" onClick={() => { setMenuOpen(false); onOpenSettings('account') }}>
              <span aria-hidden="true">◉</span> Account
            </button>
            <button type="button" role="menuitem" onClick={() => { setMenuOpen(false); onOpenSettings('models') }}>
              <span aria-hidden="true">⚙</span> Models &amp; keys
            </button>
            <button type="button" role="menuitem" onClick={() => { setMenuOpen(false); onOpenSettings('connectors') }}>
              <span aria-hidden="true">⌘</span> Connectors &amp; MCP
            </button>
            <button type="button" role="menuitem" onClick={() => { setMenuOpen(false); onOpenSettings('skills') }}>
              <span aria-hidden="true">✦</span> Skills
            </button>
            <div className="menu-divider" />
            {user ? (
              <button type="button" role="menuitem" onClick={() => { setMenuOpen(false); onSignOut() }}>
                <span aria-hidden="true">↩</span> Sign out
              </button>
            ) : (
              <button type="button" role="menuitem" onClick={() => { setMenuOpen(false); onSignIn() }}>
                <span aria-hidden="true">↪</span> Sign in
              </button>
            )}
          </div>
        )}
        <button type="button" className="side-foot" onClick={() => setMenuOpen((value) => !value)}
          aria-haspopup="menu" aria-expanded={menuOpen}>
          <span className="avatar">{(user?.name || user?.email || 'L').charAt(0).toUpperCase()}</span>
          <span className="side-foot-copy">
            <span className="name">{user?.name || user?.email || 'Guest'}</span>
            <span className="plan">{user ? 'LazyCoder account' : 'Local workspace · sign in for sync'}</span>
          </span>
          <span className="side-foot-caret" aria-hidden="true">{menuOpen ? '▾' : '▴'}</span>
        </button>
      </div>
    </aside>
  )
}
