'use client'

import { useEffect, useState } from 'react'
import SettingsPage from './SettingsPage'
import AuthModal from './AuthModal'
import { apiFetch, loadPrefs, savePrefs, getStoredUser, setToken } from '../lib/api'

// Standalone /settings route: same settings surface as the in-app overlay,
// with its own local prefs/user wiring (back link returns to the chat).
export default function SettingsRoute() {
  const [prefs, setPrefs] = useState(loadPrefs())
  const [user, setUser] = useState(null)
  const [authOpen, setAuthOpen] = useState(false)

  useEffect(() => { setUser(getStoredUser()) }, [])
  useEffect(() => {
    document.body.classList.toggle('no-motion', prefs.animations === false)
  }, [prefs.animations])

  const signOut = async () => {
    try { await apiFetch('/api/auth/logout', { method: 'POST', body: '{}' }) } catch { /* offline */ }
    setToken('', null)
    setUser(null)
  }

  return (
    <>
      <SettingsPage
        initialSection="models"
        user={user}
        onSignIn={() => setAuthOpen(true)}
        onSignOut={signOut}
        prefs={prefs}
        onPrefsChange={(next) => { setPrefs(next); savePrefs(next) }}
      />
      {authOpen && (
        <AuthModal onClose={() => setAuthOpen(false)} onAuthed={(authed) => setUser(authed)} />
      )}
    </>
  )
}
