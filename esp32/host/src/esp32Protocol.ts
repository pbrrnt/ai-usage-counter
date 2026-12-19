import type { ProviderID, ProviderState } from './types'

const PROVIDERS: ProviderID[] = ['claude', 'codex', 'gemini', 'antigravity']

export function makeEsp32Payload(providers: Record<ProviderID, ProviderState>) {
  return {
    type: 'ai_usage',
    version: 1,
    updated_at: new Date().toISOString(),
    providers: PROVIDERS.map(id => {
      const provider = providers[id]
      return {
        id,
        auth_state: provider.authState,
        session_pct: provider.sessionBar ? Math.round(provider.sessionBar.fraction * 1000) / 10 : null,
        weekly_pct: provider.weeklyBar ? Math.round(provider.weeklyBar.fraction * 1000) / 10 : null,
        lanes: provider.quotaLanes.map(lane => ({
          label: lane.label,
          pct: Math.round(lane.pct * 10) / 10,
          reset_text: lane.resetText,
        })),
      }
    }),
  }
}
