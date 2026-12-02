# Usage API

The Windows and Linux widgets include a read-only Usage API. Starting BarTab makes the machine discoverable over mDNS (UDP 5353) and serves current allowances at `http://<machine-ip>:8787/v1/usage`. Any device on the local network can read the response. The built-in listener uses all local addresses, but it accepts connections only from loopback, private (`10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`), unique-local (`fc00::/7`) and link-local addresses, and from any subnet one of the machine's interfaces is on. Other addresses, including VPN ranges such as Tailscale's `100.64.0.0/10` and other routed subnets, are disconnected before any request is read. The mDNS responder likewise answers only queries from the local link. Debug widgets and smoke tests keep their sample data local.

Sharing defaults to on for both new installations and existing settings files. In **Settings > General**, switch **Usage API** off to withdraw your account. Changes preview immediately. **Save** keeps the choice across restarts and **Cancel** restores the prior setting. For managed settings files, set `Enabled=0` in the `[UsageApi]` section.

Enabled widgets on a machine share one listener. When the hosting widget exits or opts out, another enabled widget can take over within the next heartbeat. When the last one stops, the built-in listener and its advertisement stop. A dashboard that already received a reading can retain its last offline snapshot for up to ten minutes.

## Usage history and analytics

In the desktop widget, open **Settings > Usage history** to browse monthly calendars for your account. Each day shows a Codex band above a Claude band. Choose a window for each provider or hide one to view the other alone. Weekly is selected when available. Stronger shades indicate heavier usage. Codex uses the widget’s monochrome palette, Claude uses terracotta, and Fable uses the lighter clay shade. The page shows the local SQLite file path and its current size, including the write-ahead log. **Record usage history** defaults to on. Switch it off to pause collection and keep your saved history readable. Save keeps the setting across restarts. For managed settings, set `Enabled=0` under `[UsageHistory]`.

The widget records while the dashboard is closed or disconnected. With LAN sharing off, new readings go into the private part of the local archive and are excluded from history sync. Each reading includes the OS user ID, provider, window, provider timestamp, percentage remaining and any known reset time. Heartbeats reuse the same reading. Recording starts with the first reading received after the upgrade.

Open **History** in the dashboard and choose a machine and account, then select a window for each provider to compare daily usage, including for offline machines. Dates use the local time of the computer running the widget or dashboard.

Each daily percentage adds the observed drops in remaining allowance to the day of the later reading. When readings cross a known reset, the new window starts at 100% remaining. A day can exceed 100% across multiple resets. The first reading establishes a baseline. A dash marks a day without readings, and 0% means readings showed no burn. Usage during gaps can only be attributed when a later reading reveals it.

| Database | Filename | Optional path override |
| --- | --- | --- |
| Widget or machine Usage API host | `usage-history.sqlite3` | `BARTAB_AGENT_HISTORY` |
| Dashboard | `fleet-history.sqlite3` | `BARTAB_DASHBOARD_HISTORY` |

The default directory is `%LOCALAPPDATA%\BarTab` on Windows and `$XDG_STATE_HOME/bartab` on Linux (normally `~/.local/state/bartab`). Overrides are filenames. Both databases retain raw samples across restarts without automatic expiry. The agent database belongs to the OS account running the API host. On multi-user machines, run the standalone host under a consistent account for one continuous machine archive. Each dashboard maintains its own copy.

The dashboard discovers the database identity and each participating user's high-water mark through `/v1/usage`. It fetches missing rows using `GET /v1/users/<id>/history?after=<sequence>` in pages of up to 256. It commits each page and its cursor together. Disabling the Usage API withdraws that account from LAN history requests. The independent recording switch controls local collection. Previously synced readings stay in the dashboard. Older agents still appear in the live fleet table. Upgrade a separately installed Usage API host before using the recording switch, so it understands the per-user recording preference. Upgrade the widget or standalone host on each machine to enable recording, and upgrade the dashboard to enable sync.

For custom analytics, query the dashboard SQLite database directly or use `GET /api/history/series` followed by `GET /api/history/trend?series=<id>&days=7`. For daily totals, use `GET /api/history/calendar?series=<id>&month=YYYY-MM`. Omitting the month selects the current month. The database contains the full recorded history. The HTTP trend endpoint returns 24 intervals for the requested 1, 7 or 30 days.

## Fleet reports

Open **Reports** in BarTabDashboard to automatically generate a new fleet API snapshot. Direct links, returning to the tab, clicking the selected Reports tab and changing the IANA time zone (for example `Australia/Brisbane`) all generate a fresh report. It shows weekly usage in reset order, known banked-reset expiry deadlines, expiry priorities (10% or less remaining with a deadline within 24 hours), coverage and verification gaps. **Download Markdown** exports that same snapshot. Live polling does not change an existing report.

Reports use CLI readings only and show email, ChatGPT user ID, account ID, workspace display name and contributing devices. Matching user ID/account ID pairs are grouped across devices; workspace names and emails are display fields, not grouping keys. Profiles missing either ID remain separate. No roster import, external usage readings or seat labels are required.

The report groups email and IDs in one account column. Expand **Devices and readings** to see local profiles and source timestamps. Current or retained usage stays visible beside the percentage. Markdown downloads include all identity and evidence fields as separate columns.

The main fleet table shows email, user ID and account ID alongside the local OS user. Search matches these identifiers and workspace names as well as machines and local users. Missing identity is shown as unknown. It does not imply the user has signed out.

CLI readings require an online machine, an `ok` provider status and a reading no older than twice its polling interval plus 30 seconds. The newest current weekly reading wins; if none is current, the newest retained usage is labeled. Balances require a current CLI reading and are selected once per grouped account, never summed across devices. Known future deadlines are listed independently of weekly resets; incomplete expiry details are flagged.

Coverage includes discovered reporting devices only. Accounts with no reporting device cannot be inventoried by this view. Generation reads BarTab's cache, does not trigger a CLI refresh or remote audit, and cannot redeem resets. The existing ten-minute offline retention limit also applies to reports generated from the live fleet.

Report reconciliation tests can be run with `node tests/dashboard_reports.cjs`.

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

To monitor the fleet in a browser, launch **BarTabDashboard** on one machine on the LAN. Both the normal build and the matching BarTabUsageApi CI artifact include it. Double-click `BarTabDashboard.exe` or run `./BarTabDashboard`, leave it running, and it opens `http://localhost:8788/` in your default browser once the server is ready. Use `-no-browser` for unattended operation. Other devices can open `http://<dashboard-machine-ip>:8788/` when the dashboard host permits inbound TCP 8788. The default listener is all IPv4 addresses and, like the Usage API, accepts only local-network connections. All HTML, styles, and JavaScript are embedded.

The dashboard browses `_bartab._tcp.local.` every five seconds across active local addresses. It polls each discovered agent's cached usage about every ten seconds and includes machines that have yet to report users. The table shows one row per account and includes machines with no reported accounts. Search by machine, endpoint, local user ID, or username, or filter by connection status. Sort a provider column to find the lowest remaining allowance. Each row shows up to two windows per provider, including its tightest limit. Each window shows a bar and percentage for its remaining allowance, with the reset countdown alongside. The Codex resets column shows the available earned reset count at the last reading and the earliest known upcoming expiry. Select the column heading to sort by expiry. Expand the machine name for every window, exact reset times in your local time zone, and individual credit titles, descriptions, statuses, grant dates and expiries when available. The complete aggregated snapshot is also available at `GET /api/fleet` on the dashboard.

When an agent stops answering HTTP, its row shows **Unreachable** with its last successful snapshot. After 20 seconds without a discovery reply it shows **Offline**. The dashboard forgets a machine after ten minutes without discovery. Its cache lives in memory.

Use `BarTabDashboard -interface 192.168.1.20 -listen 127.0.0.1:8788` to discover on a particular local address and serve the dashboard only on loopback. Discovery requires multicast on the local link and an agent with mDNS enabled. The API lists the users on that machine who have sharing enabled.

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

A user can also have a `codex_resets` object with `available_count` and an optional `credits` array. The count comes from Codex and can exceed the number of details supplied. A credit may include `type`, `status`, `title`, `description`, `granted_at` and `expires_at`. A null expiry means the credit does not expire. A missing expiry is unknown. Only future expiries on available credits qualify for the next known expiry. Older widgets continue to provide their existing usage fields. For a mixed deployment, update the dashboard and any standalone Usage API hosts before updating the widgets.

Provider status is `pending` before a first reading, `ok` for a fresh reading, `stale` for retained allowances, `error` for a failed read with no prior allowance, `missing` for an undetected CLI, or `disabled` by user preference. A zero percentage is a measured exhausted allowance. A GET only reads the cache. It cannot trigger a provider refresh.

The widget republishes on changes and sends a heartbeat every five seconds while sharing is enabled. A previously successful reading becomes stale after a failed refresh, when polling pauses, after 90 seconds without a publication, or when its age exceeds twice the configured provider interval plus 30 seconds. The API stops returning a user after 24 hours without a publication. Restarting the agent clears its in-memory cache. Active widgets repopulate it on their next publication.

Widgets submit readings through the machine-local `@BarTab.UsageApi.v1` abstract Unix socket on Linux or the `BarTab.Fleet.v1` named pipe on Windows. The host takes the user identity from the OS. On Linux, deployments using a filesystem socket can set `BARTAB_USAGE_API_SOCKET` to the same path in the host and widgets. The older `BARTAB_FLEET_SOCKET` setting is also recognized. The LAN response includes account identifiers, provider allowances and timestamps. Provider credentials, executable paths and raw CLI errors stay on the machine.

## Extended provider details

Each `providers.codex` reading now includes `plan`, `credit_balance`, `unlimited_credits`, optional `has_credits`, and `details`. The `details.account` object is the complete successful Codex `account/read` result, including `userId`, `requiresOpenaiAuth`, and the `account` object (authentication type, email, plan type and workspace name when supplied). `details.usage` is the complete `account/rateLimits/read` result, including all limit buckets, credit information, reset credit details and additional fields supplied by the CLI. Claude publishes its complete existing `get_usage` result under `providers.claude.details.usage`, plus normalized plan/credit fields. No additional Claude identity endpoint is queried.

These are structured results from read-only account/usage endpoints, not auth files, tokens, RPC envelopes, executable paths or raw errors. They travel through both the machine Usage API and `/api/fleet`, so server-side consumers can select fields without a widget update. Provider details share the reading's freshness status and timestamp; absent identity must not be interpreted as a signed-out account. An unsupported `account/read` returns usage without identity.

The existing 16 KiB publication limit still applies. Normalized usage and reset schedules are retained, and optional result objects that do not fit are omitted with `details_omitted: true`. Details are bounded to 12 nesting levels at the API host. Upgrade standalone API hosts and dashboards before widgets: older hosts reject the added provider fields. Sharing identity follows the existing Usage API switch and LAN access rules. Reports automatically group matching CLI user ID/account ID pairs and leave profiles with incomplete identity separate.
