# Usage API

The Windows and Linux widgets include a read-only Usage API. Starting BarTab makes the machine discoverable over mDNS (UDP 5353) and serves current allowances at `http://<machine-ip>:8787/v1/usage`. Any device that can reach the port can read the response. The built-in listener uses all local addresses. Debug widgets and smoke tests keep their sample data local.

Sharing defaults to on for both new installations and existing settings files. In **Settings > General**, switch **Usage API** off to withdraw your account. Changes preview immediately. **Save** keeps the choice across restarts and **Cancel** restores the prior setting. For managed settings files, set `Enabled=0` in the `[UsageApi]` section.

Enabled widgets on a machine share one listener. When the hosting widget exits or opts out, another enabled widget can take over within the next heartbeat. When the last one stops, the built-in listener and its advertisement stop.

## Optional standalone host

Administrators who want a persistent listener or a specific interface can start `BarTabUsageApi` before the widgets. Widgets then publish to that process and honor the same per-user setting. A standalone host keeps serving even when its user list is empty.

```sh
./BarTabUsageApi -listen eth0:8787
```

```powershell
.\BarTabUsageApi.exe -listen "Ethernet:8787"
```

Omit `-listen` for the built-in defaults, or use `-mdns=false` for HTTP access by address alone. An explicit interface name selects its first IPv4 address when available. Restart an explicitly bound host if that address changes. When upgrading a machine with the old BarTabFleet service, stop or replace that service so the new host can acquire the port.

## Discover and query

Browse for `_bartab._tcp.local.` and use the resolved address and port. The TXT record contains `api=1`. One advertisement represents the whole machine. With Avahi's command-line tools, run `avahi-browse -rt _bartab._tcp`.

```sh
curl http://192.168.1.20:8787/v1/usage
curl http://192.168.1.20:8787/v1/users/1000/usage
```

The first route returns a hostname in `device_id` and an array of users. The second returns a single user object or HTTP 404. Each user has a machine-local `user_id` (Linux UID or Windows SID), a `username` when the OS can resolve it, `last_seen_at`, and `providers.codex` and `providers.claude`. All timestamps are UTC Unix seconds. For example, a Codex entry can look like this.

```json
{
  "status": "ok",
  "interval_seconds": 60,
  "last_success_at": 1796083200,
  "windows": [
    {"label": "Weekly", "remaining_percent": 0, "resets_at": 1796169600}
  ]
}
```

A user can also have a `codex_resets` object with `available_count` and an optional `credits` array. The count comes from Codex and can exceed the number of details supplied. A credit may include `type`, `status`, `title`, `description`, `granted_at` and `expires_at`. A null expiry means the credit does not expire. A missing expiry is unknown. Only future expiries on available credits qualify for the next known expiry. Older widgets continue to provide their existing usage fields. For a mixed deployment, update any standalone Usage API hosts before updating the widgets.

Provider status is `pending` before a first reading, `ok` for a fresh reading, `stale` for retained allowances, `error` for a failed read with no prior allowance, `missing` for an undetected CLI, or `disabled` by user preference. A zero percentage is a measured exhausted allowance. A GET only reads the cache. It cannot trigger a provider refresh.

The widget republishes on changes and sends a heartbeat every five seconds while sharing is enabled. A previously successful reading becomes stale after a failed refresh, when polling pauses, after 90 seconds without a publication, or when its age exceeds twice the configured provider interval plus 30 seconds. The API stops returning a user after 24 hours without a publication. Restarting the agent clears its in-memory cache. Active widgets repopulate it on their next publication.

Widgets submit readings through the machine-local `@BarTab.UsageApi.v1` abstract Unix socket on Linux or the `BarTab.Fleet.v1` named pipe on Windows. The host takes the user identity from the OS. On Linux, deployments using a filesystem socket can set `BARTAB_USAGE_API_SOCKET` to the same path in the host and widgets. The older `BARTAB_FLEET_SOCKET` setting is also recognized. The LAN response includes account identifiers, provider allowances and timestamps. Provider credentials, executable paths and raw CLI errors stay on the machine.
