import { create } from 'zustand'
import { invoke } from '@tauri-apps/api/core'
import { listen } from '@tauri-apps/api/event'
import { getCurrentWindow, PhysicalPosition, LogicalSize, currentMonitor } from '@tauri-apps/api/window'
import type { ProviderID, ProviderState, AppState, AntigravityUsage, ProviderUsageResult, ExpandDir, ExpandSetting, HoverMode, Theme } from './types'
import { ALL_PROVIDERS } from './types'
import { formatCountdown, formatResetLabel, formatClockTime, loadJSON, saveJSON } from './utils'
import { checkProviderResets, checkAntigravityResets, clearProviderTracking, saveTracking, sendUsageSummary } from './resetNotify'
import { isDaytime } from './sunTimes'
import { sendEsp32Snapshot } from './esp32Protocol'

const COMPACT_HEIGHT = 44

let refreshInFlight = false
let refreshQueued = false
// initWindow registers listeners/intervals it never tears down; React
// StrictMode mounts twice in dev, so guard here rather than relying on
// the caller's effect running once.
let windowInitialized = false

// The full size the overlay expands to (validated saved size, or layout default).
function targetFullSize(twoCol: boolean): { w: number; h: number } {
  let w = twoCol ? 640 : 320
  let h = 500
  const saved = localStorage.getItem('windowSize')
  if (saved) {
    try {
      const s = JSON.parse(saved) as { w: number; h: number }
      if (s.w >= 280 && s.h >= 200) { w = s.w; h = s.h }
    } catch {}
  }
  return { w, h }
}

// Pick the expand direction from where the window sits on its monitor: grow into
// whichever edge has room (vertical preferred, since height grows the most).
function computeAutoDir(
  pos: { x: number; y: number },
  size: { width: number; height: number },
  mon: { position: { x: number; y: number }; size: { width: number; height: number }; scaleFactor: number },
  fullWp: number,
  fullHp: number,
): ExpandDir {
  const taskbar = Math.round(48 * (mon.scaleFactor || 1))
  const needH = Math.max(0, fullHp - size.height)
  const below = (mon.position.y + mon.size.height - taskbar) - (pos.y + size.height)
  const above = pos.y - mon.position.y
  if (below >= needH) return 'down'
  if (above >= needH) return 'up'
  const needW = Math.max(0, fullWp - size.width)
  const right = (mon.position.x + mon.size.width) - (pos.x + size.width)
  const left = pos.x - mon.position.x
  if (needW > 0 && right >= needW) return 'right'
  if (needW > 0 && left >= needW) return 'left'
  return below >= above ? 'down' : 'up'
}

// Keep the window fully on its monitor (minus the taskbar) so an expand can
// never push it off-screen beyond recovery.
function clampToMonitor(
  x: number, y: number, wp: number, hp: number,
  mon: { position: { x: number; y: number }; size: { width: number; height: number }; scaleFactor: number },
): WinPoint {
  const taskbar = Math.round(48 * (mon.scaleFactor || 1))
  const minX = mon.position.x
  const minY = mon.position.y
  const maxX = mon.position.x + mon.size.width - wp
  const maxY = mon.position.y + mon.size.height - taskbar - hp
  return {
    x: Math.round(Math.max(minX, Math.min(x, maxX))),
    y: Math.round(Math.max(minY, Math.min(y, maxY))),
  }
}

// Compute the new top-left (physical px) so the window grows toward `dir`,
// keeping the opposite edge pinned (and centering the perpendicular axis).
type WinPoint = { x: number; y: number }
function anchoredPos(
  pos: WinPoint,
  oldSize: { width: number; height: number },
  newWp: number,
  newHp: number,
  dir: ExpandDir,
): WinPoint {
  const cx = pos.x + oldSize.width / 2
  const cy = pos.y + oldSize.height / 2
  switch (dir) {
    case 'up':    return { x: Math.round(cx - newWp / 2), y: Math.round(pos.y + oldSize.height - newHp) }
    case 'left':  return { x: Math.round(pos.x + oldSize.width - newWp), y: Math.round(cy - newHp / 2) }
    case 'right': return { x: pos.x, y: Math.round(cy - newHp / 2) }
    case 'down':
    default:      return { x: Math.round(cx - newWp / 2), y: pos.y }
  }
}

interface Store extends AppState {
  showSettings: boolean
  visibleProviders: ProviderID[]
  refreshInterval: number
  autoDim: boolean
  petIcon: string
  expandDirection: ExpandSetting
  autoResolved: ExpandDir
  hoverMode: HoverMode
  theme: Theme
  postalCode: string

  refreshAll: () => Promise<void>
  loadProviderAuthStates: () => Promise<void>
  openLoginWindow: (provider: ProviderID) => Promise<void>
  signOutProvider: (provider: ProviderID) => Promise<void>
  setMenubarSource: (id: ProviderID) => void
  setOpacity: (v: number) => void
  setAutoDim: (v: boolean) => void
  setHoverMode: (v: HoverMode) => void
  setTheme: (v: Theme) => void
  setPostalCode: (v: string) => void
  setAlwaysOnTop: (v: boolean) => void
  setShowSettings: (v: boolean) => void
  setCompact: (v: boolean) => Promise<void>
  hideWindow: () => Promise<void>
  initWindow: () => Promise<void>

  setVisibleProviders: (ids: ProviderID[]) => void
  toggleProviderVisible: (id: ProviderID) => void
  setRefreshInterval: (v: number) => void
  setPetIcon: (v: string) => void
  cycleExpandDirection: () => void
  refreshAutoDir: () => Promise<void>
}

const defaultProvider = (): ProviderState => ({
  authState: 'signed_out',
  sessionBar: null,
  weeklyBar: null,
  quotaLanes: [],
  fetchedAt: null,
  usingLocal: false,
})

const PROVIDER_CACHE_KEY = 'providerCache'

// Last-known usage, shown immediately on launch instead of a blank screen
// while the real (slow — real hidden webview per provider) fetch is in
// flight. Purely a cosmetic head start; refreshAll() overwrites it as soon
// as fresh data lands, same as loadProviderAuthStates() already does for
// authState.
function loadProviderCache(): Record<ProviderID, ProviderState> | null {
  const parsed = loadJSON<Record<ProviderID, ProviderState>>(PROVIDER_CACHE_KEY)
  if (!parsed) return null
  for (const id of ALL_PROVIDERS) {
    const p = parsed[id]
    if (p?.fetchedAt) p.fetchedAt = new Date(p.fetchedAt)
  }
  return parsed
}

function saveProviderCache(providers: Record<ProviderID, ProviderState>) {
  saveJSON(PROVIDER_CACHE_KEY, providers)
}

function mapProviderUsage(u: ProviderUsageResult): ProviderState {
  const pctToFraction = (pct: number | null) => pct != null ? pct / 100 : 0
  return {
    authState: u.is_auth_expired ? 'expired' : 'signed_in',
    usingLocal: false,
    fetchedAt: new Date(u.fetched_at),
    quotaLanes: u.quota_lanes.map(l => ({
      id: l.id,
      label: l.label,
      group: l.group,
      pct: l.pct,
      resetText: l.reset_text,
      resetSecs: l.reset_secs,
    })),
    sessionBar: u.session_pct != null ? {
      fraction: pctToFraction(u.session_pct),
      usedText: `${u.session_pct.toFixed(1)}%`,
      limitText: '100%',
      resetLabel: u.session_reset_secs != null ? `Resets ${formatClockTime(u.session_reset_secs)} (${formatCountdown(u.session_reset_secs)})` : '',
      resetSecs: u.session_reset_secs,
      isActive: true,
    } : null,
    weeklyBar: u.weekly_pct != null ? {
      fraction: pctToFraction(u.weekly_pct),
      usedText: `${u.weekly_pct.toFixed(1)}%`,
      limitText: '100%',
      resetLabel: u.weekly_reset_secs != null ? formatResetLabel(u.weekly_reset_secs) : '',
      resetSecs: u.weekly_reset_secs,
      isActive: true,
    } : null,
  }
}

// 'auto' means "no override" — let the prefers-color-scheme CSS media query
// decide. 'light'/'dark' pin it regardless of the OS setting. 'sunset'
// resolves to light/dark based on the sun position for postalCode, then
// applies that like a manual pin — re-called periodically since the
// sunrise/sunset boundary moves as time passes (see initWindow).
function applyTheme(theme: Theme, postalCode: string) {
  if (theme === 'auto') {
    document.documentElement.removeAttribute('data-theme')
  } else if (theme === 'sunset') {
    document.documentElement.setAttribute('data-theme', isDaytime(postalCode) ? 'light' : 'dark')
  } else {
    document.documentElement.setAttribute('data-theme', theme)
  }
}

export const useStore = create<Store>((set, get) => ({
  providers: loadProviderCache() ?? {
    claude: defaultProvider(),
    codex: defaultProvider(),
    gemini: defaultProvider(),
    antigravity: defaultProvider(),
  },
  menubarSource: (localStorage.getItem('menubarSource') as ProviderID) || 'claude',
  isLoading: false,
  opacity: (() => {
    const v = Number(localStorage.getItem('idleOpacity'))
    return v > 0 ? v : 0.4
  })(),
  autoDim: localStorage.getItem('autoDim') !== 'false',
  alwaysOnTop: localStorage.getItem('alwaysOnTop') !== 'false',
  compact: false,
  hoverMode: (localStorage.getItem('hoverMode') as HoverMode) || 'off',
  theme: (() => {
    const t = (localStorage.getItem('theme') as Theme) || 'auto'
    applyTheme(t, localStorage.getItem('postalCode') || '10110')
    return t
  })(),
  postalCode: localStorage.getItem('postalCode') || '10110',
  showSettings: false,
  visibleProviders: (() => {
    try {
      const stored = localStorage.getItem('visibleProviders')
      return stored ? JSON.parse(stored) : ALL_PROVIDERS
    } catch {
      return ALL_PROVIDERS
    }
  })(),
  refreshInterval: Number(localStorage.getItem('refreshInterval')) || 60,
  // Off by default — user opts in by setting an emoji in Settings.
  petIcon: localStorage.getItem('petIcon') ?? '',
  expandDirection: (localStorage.getItem('expandDirection') as ExpandSetting) || 'auto',
  autoResolved: 'down',

  loadProviderAuthStates: async () => {
    for (const provider of ['claude', 'codex', 'gemini'] as ProviderID[]) {
      try {
        const authState = await invoke<string>('get_provider_auth_state', { provider })
        set(state => ({
          providers: {
            ...state.providers,
            [provider]: {
              ...state.providers[provider],
              authState: authState as 'signed_in' | 'signed_out' | 'expired',
            },
          },
        }))
      } catch (e) {
        // ignore — stays signed_out
      }
    }
  },

  openLoginWindow: async (provider: ProviderID) => {
    await invoke('open_login_window', { provider })
  },

  signOutProvider: async (provider: ProviderID) => {
    await invoke('sign_out_provider', { provider })
    clearProviderTracking(provider)
    set(state => ({
      providers: {
        ...state.providers,
        [provider]: { ...state.providers[provider], authState: 'signed_out', sessionBar: null, weeklyBar: null, quotaLanes: [] },
      },
    }))
  },

  refreshAll: async () => {
    // One cycle at a time. Overlapping cycles drive the same hidden worker
    // window from two places (a Gemini cycle can outlast the refresh
    // interval) and can land results out of order, which looks like a reset.
    // A request made mid-cycle (manual ↻, a fresh login) runs right after.
    if (refreshInFlight) {
      refreshQueued = true
      return
    }
    refreshInFlight = true
    set({ isLoading: true })

    // Each provider's fetch is independent — run them concurrently so total
    // wait is the slowest single provider, not the sum of all of them (each
    // one spins up a real hidden webview against the real site, tens of
    // seconds is normal per provider, and that used to stack up serially).
    const fetchProvider = async (id: 'claude' | 'codex' | 'gemini') => {
      const auth = get().providers[id].authState
      if (auth !== 'signed_in' && auth !== 'expired') return
      try {
        const result = await invoke<ProviderUsageResult | null>(`get_${id}_usage`)
        // Signed out while this was in flight — drop the stale result rather
        // than re-creating the tracking baseline sign-out just cleared.
        if (!result || get().providers[id].authState === 'signed_out') return
        set(state => ({ providers: { ...state.providers, [id]: mapProviderUsage(result) } }))
        checkProviderResets(id, result)
      } catch (e) {
        console.error(`${id} usage error:`, e)
      }
    }

    const fetchAntigravity = async () => {
      try {
        const antiUsage = await invoke<AntigravityUsage | null>('get_antigravity_usage')
        if (antiUsage) {
          set(state => ({
            providers: {
              ...state.providers,
              antigravity: {
                authState: 'signed_in',
                sessionBar: null,
                weeklyBar: null,
                quotaLanes: antiUsage.lanes.map(l => ({
                  id: l.id,
                  label: l.label,
                  group: l.group,
                  pct: l.pct,
                  resetText: l.reset_text,
                  resetSecs: l.reset_secs,
                })),
                fetchedAt: new Date(antiUsage.fetched_at),
                usingLocal: true,
              }
            }
          }))
          checkAntigravityResets(antiUsage)
        } else {
          set(state => ({
            providers: {
              ...state.providers,
              antigravity: {
                ...state.providers.antigravity,
                authState: 'signed_out',
              }
            }
          }))
        }
      } catch (e) {
        console.error('Antigravity usage error:', e)
      }
    }

    await Promise.allSettled([fetchProvider('claude'), fetchProvider('codex'), fetchProvider('gemini'), fetchAntigravity()])

    set({ isLoading: false })
    saveProviderCache(get().providers)
    saveTracking()

    void sendEsp32Snapshot(get().providers)

    // Update tray title
    const state = get()
    const provider = state.providers[state.menubarSource]
    const fraction = provider?.sessionBar?.fraction ?? 0
    const pct = Math.round(fraction * 100)
    try {
      await invoke('update_tray_title', { title: `AI Usage — ${pct}%` })
    } catch (e) {
      // ignore
    }

    refreshInFlight = false
    if (refreshQueued) {
      refreshQueued = false
      get().refreshAll()
    }
  },

  setVisibleProviders: (ids) => {
    if (ids.length === 0) return
    set({ visibleProviders: ids })
    localStorage.setItem('visibleProviders', JSON.stringify(ids))
  },
  toggleProviderVisible: (id) => {
    const current = get().visibleProviders
    if (current.includes(id)) {
      if (current.length > 1) {
        const next = current.filter(x => x !== id)
        set({ visibleProviders: next })
        localStorage.setItem('visibleProviders', JSON.stringify(next))
      }
    } else {
      const next = [...current, id]
      set({ visibleProviders: next })
      localStorage.setItem('visibleProviders', JSON.stringify(next))
    }
  },
  setRefreshInterval: (v) => {
    const valid = Math.max(30, v)
    set({ refreshInterval: valid })
    localStorage.setItem('refreshInterval', String(valid))
  },
  setPetIcon: (v) => {
    set({ petIcon: v })
    localStorage.setItem('petIcon', v)
  },
  cycleExpandDirection: () => {
    const order: ExpandSetting[] = ['auto', 'down', 'up', 'left', 'right']
    const next = order[(order.indexOf(get().expandDirection) + 1) % order.length]
    set({ expandDirection: next })
    localStorage.setItem('expandDirection', next)
    if (next === 'auto') get().refreshAutoDir()
  },

  // When in auto mode, recompute which way to grow from the current screen spot.
  refreshAutoDir: async () => {
    if (get().expandDirection !== 'auto') return
    try {
      const win = getCurrentWindow()
      const sf = await win.scaleFactor()
      const pos = await win.outerPosition()
      const size = await win.outerSize()
      const mon = await currentMonitor()
      if (!mon) return
      const twoCol =
        get().visibleProviders.includes('antigravity') &&
        get().visibleProviders.some(id => id !== 'antigravity')
      const t = targetFullSize(twoCol)
      const dir = computeAutoDir(pos, size, mon, Math.round(t.w * sf), Math.round(t.h * sf))
      if (dir !== get().autoResolved) set({ autoResolved: dir })
    } catch {}
  },

  setMenubarSource: id => {
    set({ menubarSource: id })
    localStorage.setItem('menubarSource', id)
  },

  setOpacity: v => {
    set({ opacity: v })
    localStorage.setItem('idleOpacity', String(v))
  },

  setAutoDim: v => {
    set({ autoDim: v })
    localStorage.setItem('autoDim', String(v))
  },

  setHoverMode: v => {
    set({ hoverMode: v })
    localStorage.setItem('hoverMode', v)
  },

  setTheme: v => {
    set({ theme: v })
    localStorage.setItem('theme', v)
    applyTheme(v, get().postalCode)
  },

  setPostalCode: v => {
    set({ postalCode: v })
    localStorage.setItem('postalCode', v)
    if (get().theme === 'sunset') applyTheme('sunset', v)
  },

  setAlwaysOnTop: async v => {
    set({ alwaysOnTop: v })
    localStorage.setItem('alwaysOnTop', String(v))
    try { await getCurrentWindow().setAlwaysOnTop(v) } catch {}
  },

  setShowSettings: v => set({ showSettings: v }),

  setCompact: async v => {
    const win = getCurrentWindow()
    const setting = get().expandDirection
    try {
      const sf = await win.scaleFactor()
      const pos = await win.outerPosition()
      const oldSize = await win.outerSize()
      const mon = await currentMonitor()

      const twoCol =
        get().visibleProviders.includes('antigravity') &&
        get().visibleProviders.some(id => id !== 'antigravity')

      let w: number
      let h: number
      if (v) {
        // Collapse: remember the current full size first (ignore tiny values).
        const cur = (await win.innerSize()).toLogical(sf)
        if (cur.height > 120) {
          localStorage.setItem('windowSize', JSON.stringify({ w: Math.round(cur.width), h: Math.round(cur.height) }))
        }
        w = 320
        h = COMPACT_HEIGHT
      } else {
        // Expand to the saved full size (validated), or a sensible default.
        const t = targetFullSize(twoCol)
        w = t.w
        h = t.h
      }

      const newWp = Math.round(w * sf)
      const newHp = Math.round(h * sf)

      // Resolve the grow direction. In auto: compute fresh from the screen
      // position when expanding; reuse the last resolved value when collapsing
      // so the pill returns to where it came from.
      let dir: ExpandDir
      if (setting === 'auto') {
        if (v) {
          dir = get().autoResolved
        } else {
          dir = mon ? computeAutoDir(pos, oldSize, mon, newWp, newHp) : 'down'
          set({ autoResolved: dir })
        }
      } else {
        dir = setting
      }

      // Pin the opposite edge so the window grows toward `dir`, then clamp to the
      // monitor so it can never slip off-screen (recoverable in every case).
      let np = anchoredPos(pos, oldSize, newWp, newHp, dir)
      if (mon) np = clampToMonitor(np.x, np.y, newWp, newHp, mon)
      set({ compact: v })
      localStorage.setItem('compact', String(v))
      await win.setSize(new LogicalSize(w, h))
      await win.setPosition(new PhysicalPosition(np.x, np.y))
    } catch {
      set({ compact: v })
      localStorage.setItem('compact', String(v))
    }
  },

  hideWindow: async () => {
    try { await getCurrentWindow().hide() } catch {}
  },

  initWindow: async () => {
    if (windowInitialized) return
    windowInitialized = true
    // Load Codex/Gemini auth states from disk before showing UI
    await useStore.getState().loadProviderAuthStates()

    try {
      const win = getCurrentWindow()

      // Restore saved position, or place bottom-right on first launch
      const saved = localStorage.getItem('windowPos')
      if (saved) {
        const { x, y } = JSON.parse(saved) as { x: number; y: number }
        await win.setPosition(new PhysicalPosition(x, y))
      } else {
        // First launch: place overlay at bottom-right near system tray
        try {
          const monitor = await currentMonitor()
          if (monitor) {
            const { width, height } = monitor.size
            const scaleFactor = monitor.scaleFactor
            // overlay is 320×500 logical px, convert to physical
            const overlayW = Math.round(320 * scaleFactor)
            const overlayH = Math.round(500 * scaleFactor)
            const margin = Math.round(16 * scaleFactor)
            const taskbarH = Math.round(48 * scaleFactor)
            await win.setPosition(new PhysicalPosition(
              width - overlayW - margin,
              height - overlayH - taskbarH - margin,
            ))
          }
        } catch {}
        // Show first-launch notification pointing to tray icon
        await invoke('show_first_launch_tip').catch(() => {})
      }

      // Apply always-on-top
      await win.setAlwaysOnTop(get().alwaysOnTop)

      // Restore compact mode
      const savedCompact = localStorage.getItem('compact') === 'true'
      if (savedCompact) {
        set({ compact: true })
        await win.setSize(new LogicalSize(320, COMPACT_HEIGHT))
      }

      // Recover a window that ended up off-screen (e.g. a previously saved
      // off-screen position): pull it back fully onto the monitor.
      try {
        const mon = await currentMonitor()
        if (mon) {
          const size = await win.outerSize()
          const cur = await win.outerPosition()
          const np = clampToMonitor(cur.x, cur.y, size.width, size.height, mon)
          if (np.x !== cur.x || np.y !== cur.y) {
            await win.setPosition(new PhysicalPosition(np.x, np.y))
          }
        }
      } catch {}

      // Save position whenever window moves, and (throttled) re-pick the auto
      // grow direction so the arrow reflects where it'll expand from here.
      let lastAutoTick = 0
      await win.listen('tauri://move', async () => {
        const pos = await win.outerPosition()
        localStorage.setItem('windowPos', JSON.stringify({ x: pos.x, y: pos.y }))
        const now = Date.now()
        if (now - lastAutoTick > 250) {
          lastAutoTick = now
          get().refreshAutoDir()
        }
      })

      // Save size whenever the user resizes (ignore the compact pill and any
      // transient tiny sizes so an expand can always restore a usable size).
      await win.listen('tauri://resize', async () => {
        if (get().compact) return
        try {
          const sf = await win.scaleFactor()
          const size = (await win.innerSize()).toLogical(sf)
          if (size.height < 120) return
          localStorage.setItem('windowSize', JSON.stringify({
            w: Math.round(size.width),
            h: Math.round(size.height),
          }))
        } catch {}
      })

      // Listen for tray toggle-compact event
      await win.listen('toggle-compact', () => {
        const next = !useStore.getState().compact
        useStore.getState().setCompact(next)
        localStorage.setItem('compact', String(next))
      })

      // Hover modes (mutually exclusive, picked via hoverMode):
      // 'pill' — collapse to the floating pill a short beat after the cursor
      //          leaves the window, expand again on hover.
      // 'tray' — hide entirely; fly out from the system tray icon on hover,
      //          like the Windows News and Interests widget.
      // Bound to <html> rather than a component — Settings renders as a sibling
      // overlay, not a child of .overlay, so this must be tracked above both.
      let hoverLeaveTimer: ReturnType<typeof setTimeout> | null = null
      let trayHideTimer: ReturnType<typeof setTimeout> | null = null
      const docRoot = document.documentElement

      docRoot.addEventListener('mouseleave', () => {
        const mode = get().hoverMode
        if (mode === 'pill') {
          if (hoverLeaveTimer) clearTimeout(hoverLeaveTimer)
          hoverLeaveTimer = setTimeout(() => {
            const s = get()
            if (s.hoverMode === 'pill' && !s.compact && !s.showSettings) s.setCompact(true)
          }, 900)
        } else if (mode === 'tray') {
          if (trayHideTimer) clearTimeout(trayHideTimer)
          trayHideTimer = setTimeout(() => {
            const s = get()
            if (s.hoverMode === 'tray' && !s.showSettings) s.hideWindow()
          }, 400)
        }
      })
      docRoot.addEventListener('mouseenter', () => {
        if (hoverLeaveTimer) { clearTimeout(hoverLeaveTimer); hoverLeaveTimer = null }
        if (trayHideTimer) { clearTimeout(trayHideTimer); trayHideTimer = null }
        const s = get()
        if (s.hoverMode === 'pill' && s.compact) s.setCompact(false)
      })

      // Tray icon hover (mode: 'tray'): Rust emits these on every Enter/Leave
      // regardless of the setting — ignore them here unless 'tray' is active.
      await listen<{ x: number; y: number; width: number; height: number }>(
        'tray-hover-enter',
        async (event) => {
          if (get().hoverMode !== 'tray') return
          if (trayHideTimer) { clearTimeout(trayHideTimer); trayHideTimer = null }
          if (get().compact) await get().setCompact(false)
          try {
            const size = await win.outerSize()
            const margin = 8
            let x = Math.round(event.payload.x + event.payload.width - size.width)
            let y = Math.round(event.payload.y - size.height - margin)
            const mon = await currentMonitor()
            if (mon) {
              const np = clampToMonitor(x, y, size.width, size.height, mon)
              x = np.x; y = np.y
            }
            await win.setPosition(new PhysicalPosition(x, y))
          } catch {}
          await win.show()
          await win.setFocus()
        },
      )
      await listen('tray-hover-leave', () => {
        if (get().hoverMode !== 'tray') return
        if (trayHideTimer) clearTimeout(trayHideTimer)
        trayHideTimer = setTimeout(() => {
          const s = get()
          if (s.hoverMode === 'tray' && !s.showSettings) s.hideWindow()
        }, 400)
      })

      // Keep the overlay above the taskbar and other windows. Windows can drop
      // a topmost window behind the (also-topmost) taskbar when another app
      // minimizes/restores, so re-assert topmost on focus and on a short timer.
      const reassertTopmost = () => {
        if (get().alwaysOnTop) win.setAlwaysOnTop(true).catch(() => {})
      }
      await win.listen('tauri://focus', reassertTopmost)
      setInterval(reassertTopmost, 2000)

      // Sunset theme mode: the light/dark boundary moves as time passes, so
      // re-resolve it periodically rather than only once at launch/setting-change.
      setInterval(() => {
        if (get().theme === 'sunset') applyTheme('sunset', get().postalCode)
      }, 60_000)

      // Reverse direction: a /usage message from the configured Telegram
      // chat replies with current usage for every connected provider.
      // Reports the in-memory state as-is (already kept fresh by the
      // regular refresh loop) rather than triggering a fresh fetch.
      setInterval(async () => {
        try {
          const triggered = await invoke<boolean>('poll_telegram_usage_command')
          if (triggered) sendUsageSummary(get().providers)
        } catch (e) {
          console.error('Telegram poll failed:', e)
        }
      }, 20_000)

      // ESP32 display: fill the screen as soon as it connects, then keep its
      // clock and countdowns right between (possibly much slower) refreshes.
      await listen<string | null>('esp32-connection', (event) => {
        if (event.payload) void sendEsp32Snapshot(get().providers)
      })
      setInterval(() => void sendEsp32Snapshot(get().providers), 60_000)

      // Refresh auth state when a provider login window closes
      await listen<string>('auth-state-changed', (event) => {
        const provider = event.payload as ProviderID
        // A login (including Re-sign in from "expired", which never goes
        // through signOutProvider) may be a different account — start its
        // tracking fresh rather than comparing against the old baseline.
        clearProviderTracking(provider)
        set(state => ({
          providers: {
            ...state.providers,
            [provider]: { ...state.providers[provider], authState: 'signed_in' },
          },
        }))
        // Immediately fetch usage for the newly logged-in provider
        useStore.getState().refreshAll()
      })

      // Seed the auto grow-direction arrow from the restored position.
      get().refreshAutoDir()
    } catch {}
  },
}))
