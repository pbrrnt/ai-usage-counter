import { invoke } from '@tauri-apps/api/core'
import type { ProviderID, ProviderState } from './types'

const PROVIDERS: ProviderID[] = ['claude', 'codex', 'gemini', 'antigravity']

const pct1 = (pct: number) => Math.round(pct * 10) / 10

// resetSecs is relative to when the provider was fetched. Re-base it on now, so
// a snapshot sent between fetches doesn't push the display's countdown back up.
function secsUntilReset(resetSecs: number | null, fetchedAt: Date | null): number | null {
  if (resetSecs == null || !fetchedAt) return null
  const left = Math.round(resetSecs - (Date.now() - fetchedAt.getTime()) / 1000)
  return left > 0 ? left : null
}

export function makeEsp32Payload(providers: Record<ProviderID, ProviderState>) {
  return {
    type: 'ai_usage',
    version: 1,
    updated_at: new Date().toISOString(),
    providers: PROVIDERS.map(id => {
      const p = providers[id]
      return {
        id,
        auth_state: p.authState,
        session_pct: p.sessionBar ? pct1(p.sessionBar.fraction * 100) : null,
        session_reset_s: secsUntilReset(p.sessionBar?.resetSecs ?? null, p.fetchedAt),
        weekly_pct: p.weeklyBar ? pct1(p.weeklyBar.fraction * 100) : null,
        weekly_reset_s: secsUntilReset(p.weeklyBar?.resetSecs ?? null, p.fetchedAt),
        lanes: p.quotaLanes.map(lane => ({
          label: lane.label,
          pct: pct1(lane.pct),
          reset_s: secsUntilReset(lane.resetSecs, p.fetchedAt),
        })),
      }
    }),
  }
}

// Having no display attached is normal, and a failed write makes the Rust side
// drop the port and look for the display again, so there is nothing to handle.
export async function sendEsp32Snapshot(providers: Record<ProviderID, ProviderState>): Promise<void> {
  try {
    await invoke('send_esp32_usage', { payload: JSON.stringify(makeEsp32Payload(providers)) })
  } catch {}
}
