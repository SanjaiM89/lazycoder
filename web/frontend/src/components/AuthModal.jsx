'use client'

import { useState } from 'react'
import { apiFetch, setToken } from '../lib/api'

// Email + password sign-in against the C++ backend user store. Guests can
// keep working locally (BYOK keys never leave the browser either way).
export default function AuthModal({ onClose, onAuthed }) {
  const [mode, setMode] = useState('login')
  const [name, setName] = useState('')
  const [email, setEmail] = useState('')
  const [password, setPassword] = useState('')
  const [error, setError] = useState('')
  const [busy, setBusy] = useState(false)

  const submit = async (event) => {
    event.preventDefault()
    setError('')
    setBusy(true)
    try {
      const user = await apiFetch(mode === 'login' ? '/api/auth/login' : '/api/auth/register', {
        method: 'POST',
        body: JSON.stringify(mode === 'login' ? { email, password } : { name, email, password }),
      })
      setToken(user.token, { id: user.id, name: user.name, email: user.email })
      onAuthed?.({ id: user.id, name: user.name, email: user.email })
      onClose()
    } catch (err) {
      setError(err.message)
    } finally {
      setBusy(false)
    }
  }

  return (
    <div className="dialog-backdrop" onClick={onClose}>
      <form className="dialog auth-dialog" onClick={(event) => event.stopPropagation()} onSubmit={submit}>
        <div className="auth-brand"><span className="brand-mark" /> LazyCoder</div>
        <h2>{mode === 'login' ? 'Welcome back' : 'Create your account'}</h2>
        <p>Sign in to sync chats, skills and memory across devices. Or close this and keep using guest mode — bring-your-own-key endpoints work either way.</p>
        {mode === 'register' && (
          <div className="field">
            <label htmlFor="auth-name">Name</label>
            <input id="auth-name" className="input" value={name} autoFocus
              onChange={(event) => setName(event.target.value)} placeholder="Your name" />
          </div>
        )}
        <div className="field">
          <label htmlFor="auth-email">Email</label>
          <input id="auth-email" className="input" type="email" required value={email}
            autoFocus={mode === 'login'}
            onChange={(event) => setEmail(event.target.value)} placeholder="you@example.com" />
        </div>
        <div className="field">
          <label htmlFor="auth-password">Password</label>
          <input id="auth-password" className="input" type="password" required value={password}
            onChange={(event) => setPassword(event.target.value)} placeholder="••••••••" />
        </div>
        {error && <div className="form-error">{error}</div>}
        <button type="submit" className="btn-primary wide" disabled={busy}>
          {busy ? 'Please wait…' : mode === 'login' ? 'Sign in' : 'Create account'}
        </button>
        <button type="button" className="link-btn" onClick={() => { setMode(mode === 'login' ? 'register' : 'login'); setError('') }}>
          {mode === 'login' ? 'New here? Create an account' : 'Already have an account? Sign in'}
        </button>
        <button type="button" className="link-btn muted" onClick={onClose}>Continue as guest</button>
      </form>
    </div>
  )
}
