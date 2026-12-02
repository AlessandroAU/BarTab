"use strict";
const byId = id => document.getElementById(id);
const fullDate = new Intl.DateTimeFormat(undefined, {dateStyle: "medium", timeStyle: "medium"});
const collator = new Intl.Collator(undefined, {numeric: true, sensitivity: "base"});
const states = {online: "Online", connecting: "Connecting", unreachable: "Unreachable", offline: "Offline",
    ok: "Current", stale: "Stale", disabled: "Disabled", error: "Error", missing: "Missing CLI", pending: "Pending"};
const providers = ["codex", "claude"];
const pageSize = 50;
let latest = {machines: [], discovery_error: ""};
let received = false;
let page = 0;
let sort = "machine";
let direction = 1;
let expanded = null;

function node(tag, className, text) {
    const element = document.createElement(tag);
    if (className) element.className = className;
    if (text !== undefined) element.textContent = text;
    return element;
}
function when(seconds) {
    if (!seconds) return "—";
    const date = new Date(seconds * 1000);
    return Number.isFinite(date.getTime()) ? fullDate.format(date) : String(seconds);
}
const resetDate = new Intl.DateTimeFormat(undefined, {
    year: "numeric", month: "short", day: "numeric", hour: "numeric", minute: "2-digit",
    second: "2-digit", timeZoneName: "short"
});
function resetWhen(seconds) {
    const date = new Date(seconds * 1000);
    return Number.isFinite(date.getTime()) ? resetDate.format(date) : "Unknown time";
}
function timeLeft(seconds, now) {
    const left = seconds - now;
    if (left < 60) return "<1m";
    const minutes = Math.floor(left / 60), hours = Math.floor(minutes / 60);
    if (hours >= 24) return Math.floor(hours / 24) + "d " + hours % 24 + "h";
    if (hours) return hours + "h " + minutes % 60 + "m";
    return minutes + "m";
}
function creditSchedule(summary, now) {
    const count = summary?.available_count;
    if (count === 0) return {count, label: "None available"};
    const available = (summary?.credits || []).filter(c => c.status === "available");
    let next = null;
    for (const c of available)
        if (c.expires_at > now && (next === null || c.expires_at < next)) next = c.expires_at;
    if (next !== null) return {count, next, label: "Expires in " + timeLeft(next, now)};
    if (count > 0 && available.length === count && available.every(c => c.expires_at === null))
        return {count, label: "No expiry"};
    if (available.some(c => c.expires_at > 0 && c.expires_at <= now))
        return {count, label: "Awaiting refresh"};
    return {count, label: "Expiry unknown"};
}
function creditSummary(row) {
    const info = node("span", "credit-summary");
    const schedule = row.schedule;
    if (!row.user || !row.user.codex_resets) {
        info.append(node("span", "unreported", row.user ? "Not reported" : "—"));
        return info;
    }
    const count = schedule.count;
    info.append(node("b", "", count == null ? "Count unknown" : count + (count === 1 ? " reset" : " resets")));
    if (count !== 0) {
        const expiry = node("span", "window-reset", schedule.label);
        if (schedule.next) expiry.title = "Next known expiry: " + resetWhen(schedule.next);
        info.append(expiry);
    }
    if (providerState(row.machine, row.user.providers.codex) === "stale") info.append(stateLabel("stale"));
    return info;
}
function creditDetails(row) {
    const section = node("section", "credit-details");
    section.append(node("h3", "", "Earned Codex resets"));
    const summary = row.user.codex_resets;
    if (!summary) {
        section.append(node("p", "timing", "Reset credits not reported."));
        return section;
    }
    const count = summary.available_count;
    const available = (summary.credits || []).filter(c => c.status === "available").length;
    const notes = [count == null ? "Available count unknown" : count + " available at last reading"];
    if (row.schedule.next) notes.push("Next known expiry " + resetWhen(row.schedule.next));
    if (!summary.credits) notes.push("Credit details not reported");
    else if (count > available) notes.push("Details reported for " + available + " of " + count + " available credits");
    section.append(node("p", "timing", notes.join(" · ")));
    for (const c of summary.credits || []) {
        const entry = node("div", "credit-entry");
        const status = c.status === "available" && c.expires_at > 0 && c.expires_at <= row.now
            ? "Expiry passed" : ({available: "Available", redeeming: "Redeeming", redeemed: "Redeemed"})[c.status] || "Unknown status";
        entry.append(node("b", "", c.title || (c.type === "codexRateLimits" ? "Codex rate-limit reset" : "Reset credit")),
            node("span", "credit-status", status));
        if (c.description) entry.append(node("p", "", c.description));
        const expiry = c.expires_at === null ? "Does not expire" : c.expires_at ? "Expires " + resetWhen(c.expires_at) : "Expiry unknown";
        entry.append(node("p", "timing", (c.granted_at ? "Granted " + resetWhen(c.granted_at) + " · " : "") + expiry));
        section.append(entry);
    }
    return section;
}
function age(seconds) {
    if (!seconds) return "—";
    const elapsed = Math.max(0, Math.floor(Date.now() / 1000) - seconds);
    if (elapsed < 60) return elapsed + "s ago";
    if (elapsed < 3600) return Math.floor(elapsed / 60) + "m ago";
    if (elapsed < 86400) return Math.floor(elapsed / 3600) + "h ago";
    return Math.floor(elapsed / 86400) + "d ago";
}
function hostName(m) { return m.usage?.device_id || m.instance.replace(/\._bartab\._tcp\.local\.$/i, ""); }
function providerState(m, p) { return m.status !== "online" && p.status === "ok" ? "stale" : p.status; }
function identifier(m, u) { return JSON.stringify([m.endpoint, m.instance, u?.user_id ?? null]); }
function stateLabel(status) { return node("span", "state " + status, states[status] || status); }

function windowReading(w, now, detailed = false) {
    const reading = node("span", "reading");
    const label = node("span", "window-label", w.label);
    label.title = w.label;

    const percent = w.remaining_percent;
    const amount = node("span", percent <= 10 ? "usage-amount low" : "usage-amount");
    amount.title = percent + "% remaining";
    const meter = node("meter", "usage-meter");
    meter.max = 100;
    meter.value = percent;
    meter.setAttribute("aria-hidden", "true"); // The adjacent number already gives the exact value.
    amount.append(meter, node("b", "", percent + "%"));

    const future = w.resets_at > now;
    const reset = node("span", "window-reset");
    reset.append(node("span", "reset-prefix", future ? "Resets in " : "Reset "),
        future ? timeLeft(w.resets_at, now) : w.resets_at ? "due" : "unknown");
    if (w.resets_at) {
        reset.title = resetWhen(w.resets_at);
        if (detailed) reset.append(node("span", "exact-reset", reset.title));
    }
    reading.append(label, amount, reset);
    return reading;
}

function providerCell(row, key) {
    const cell = node("td", "allowance " + key);
    const p = row.user?.providers[key];
    if (!p) { cell.textContent = "—"; return cell; }
    const status = providerState(row.machine, p);
    const windows = p.windows || [];
    if (!windows.length) { cell.append(stateLabel(status)); return cell; }
    const group = node("div", "readings");
    // Preserve the reported window order for comparison, including the tightest limit if there are extras.
    const visible = windows.slice(0, 2);
    const tightest = windows.reduce((a, b) => a.remaining_percent <= b.remaining_percent ? a : b);
    if (!visible.includes(tightest)) visible[1] = tightest;
    for (const w of visible) group.append(windowReading(w, row.now));
    if (windows.length > visible.length) {
        const more = node("button", "more", "+" + (windows.length - visible.length));
        more.dataset.toggle = row.id;
        more.setAttribute("aria-label", "Show all " + key + " windows for " + row.account + " on " + row.name);
        more.setAttribute("aria-expanded", String(expanded === row.id));
        group.append(more);
    }
    cell.append(group);
    if (status !== "ok") cell.append(stateLabel(status));
    return cell;
}
function detailField(list, label, value) {
    list.append(node("dt", "", label), node("dd", "", value));
}
function detailRow(row) {
    const {machine: m, user: u} = row;
    const tr = node("tr", "detail-row");
    const td = node("td"); td.colSpan = 7;
    const panel = node("div", "details");
    const info = node("dl", "metadata");
    detailField(info, "Endpoint", m.endpoint);
    detailField(info, "Service", m.instance);
    detailField(info, "Discovered", when(m.last_seen_at));
    detailField(info, "Last poll", when(m.last_poll_at));
    detailField(info, "Successful poll", when(m.last_success_at));
    if (u) {
        detailField(info, "User ID", u.user_id);
        detailField(info, "Account last seen", when(u.last_seen_at));
    }
    panel.append(info);
    if (m.history_error) panel.append(node("p", "warning", "History sync: " + m.history_error));
    if (u) {
        const data = node("div", "provider-details");
        for (const key of providers) {
            const p = u.providers[key];
            const section = node("section");
            const head = node("div", "provider-head");
            head.append(node("h3", "", key === "codex" ? "Codex" : "Claude"), stateLabel(providerState(m, p)));
            section.append(head, node("p", "timing", "Poll interval " + p.interval_seconds + "s · Last reading " + when(p.last_success_at)));
            for (const w of p.windows || []) section.append(windowReading(w, row.now, true));
            if (key === "codex") section.append(creditDetails(row));
            data.append(section);
        }
        panel.append(data);
    }
    if (m.status === "offline" || m.status === "unreachable") {
        const reason = m.status === "offline" ? "Discovery signal expired." : "Usage request failed. " + m.error;
        panel.append(node("p", "warning", reason + (m.usage ? " Showing the last successful snapshot." : "")));
    }
    td.append(panel); tr.append(td);
    return tr;
}
function accountRow(row) {
    const {machine: m, user: u} = row;
    const open = expanded === row.id;
    const tr = node("tr", open ? "data-row open" : "data-row");
    const host = node("th", "machine"); host.scope = "row";
    const toggle = node("button", "disclosure");
    toggle.dataset.toggle = row.id;
    toggle.setAttribute("aria-expanded", String(open));
    toggle.setAttribute("aria-label", "Details for " + (u ? row.account + " on " : "") + row.name);
    toggle.title = row.name + " · " + m.endpoint;
    toggle.append(node("span", "chevron"), node("span", "truncate", row.name));
    const emptyAccount = m.usage ? "No reporting users" : m.status === "connecting" ? "Awaiting snapshot" : "No snapshot";
    const mobileIdentity = node("span", "mobile-identity");
    mobileIdentity.append(node("span", "truncate", u ? row.account : emptyAccount), stateLabel(m.status));
    if (u?.codex_resets) mobileIdentity.append(creditSummary(row));
    host.append(toggle, mobileIdentity);
    const status = node("td", "status-cell"); status.append(stateLabel(m.status));
    const account = node("td", u ? "account" : "missing-account", u ? row.account : emptyAccount);
    account.title = u ? [u.username, u.user_id].filter(Boolean).join(" · ") : emptyAccount;
    if (u) {
        const id = FleetReport.identity(u);
        for (const target of [account, mobileIdentity]) {
            target.append(node("span", "provider-identity", "Email: " + (id.email || "Unknown")),
                node("span", "provider-identity", "User ID: " + (id.userId || "Unknown")),
                node("span", "provider-identity", "Account ID: " + (id.accountId || "Unknown")));
        }
    }
    const seen = node("td", "seen", age(row.seen)); seen.title = when(row.seen);
    const credits = node("td", "earned");
    credits.append(creditSummary(row));
    tr.append(host, status, account, providerCell(row, "codex"), providerCell(row, "claude"), credits, seen);
    return tr;
}

function sortValue(row) {
    if (sort === "machine") return row.name;
    if (sort === "status") return row.machine.status;
    if (sort === "account") {
        const id = FleetReport.identity(row.user);
        return row.user ? id.email || id.userId || row.account : null;
    }
    if (sort === "expiry") return row.schedule.next;
    if (sort === "seen") return row.seen || null;
    const windows = row.user?.providers[sort].windows;
    return windows?.length ? windows.reduce((min, w) => Math.min(min, w.remaining_percent), 100) : null;
}
function compare(a, b) {
    if (a.value == null && b.value != null) return 1;
    if (b.value == null && a.value != null) return -1;
    let primary = 0;
    if (a.value != null && b.value != null) {
        primary = typeof a.value === "number" ? a.value - b.value : collator.compare(a.value, b.value);
    }
    return direction * primary || collator.compare(a.name, b.name) ||
        collator.compare(a.machine.endpoint, b.machine.endpoint) || collator.compare(a.account, b.account) ||
        collator.compare(a.user?.user_id || "", b.user?.user_id || "");
}
function render() {
    const now = Math.floor(Date.now() / 1000);
    const query = byId("search").value.trim().toLowerCase();
    const filter = byId("status").value;
    const matches = value => value.toLowerCase().includes(query);
    const rows = [];
    let online = 0, users = 0, windows = 0, stale = 0;
    for (const m of latest.machines) {
        if (m.status === "online") ++online;
        const accounts = m.usage?.users || [];
        const name = hostName(m);
        const hostMatch = [name, m.endpoint, m.instance].some(matches);
        users += accounts.length;
        for (const user of accounts.length ? accounts : [null]) {
            if (user) for (const key of providers) {
                const p = user.providers[key];
                windows += p.windows?.length || 0;
                if (providerState(m, p) === "stale") ++stale;
            }
            if (filter && filter !== m.status) continue;
            const identity = FleetReport.identity(user);
            if (!hostMatch && ![user?.username || "", user?.user_id || "", identity.email || "",
                identity.userId || "", identity.accountId || "", identity.workspace || ""].some(matches)) continue;
            const row = {machine: m, user, name, now, schedule: creditSchedule(user?.codex_resets, now), account: user?.username || user?.user_id || "",
                seen: user ? user.last_seen_at : m.last_seen_at, id: identifier(m, user)};
            row.value = sortValue(row);
            rows.push(row);
        }
    }
    rows.sort(compare);
    page = Math.min(page, Math.max(0, Math.ceil(rows.length / pageSize) - 1));
    const first = page * pageSize;
    const visible = rows.slice(first, first + pageSize);
    const focus = document.activeElement;
    const fragment = document.createDocumentFragment();
    for (const row of visible) {
        fragment.append(accountRow(row));
        if (row.id === expanded) fragment.append(detailRow(row));
    }
    byId("rows").replaceChildren(fragment);
    if (focus?.dataset.toggle) {
        const replacement = Array.from(byId("rows").querySelectorAll("button")).find(button =>
            button.dataset.toggle === focus.dataset.toggle && button.getAttribute("aria-label") === focus.getAttribute("aria-label"));
        (replacement || byId("viewport")).focus({preventScroll: true});
    }
    byId("online").textContent = online + " / " + latest.machines.length;
    byId("users").textContent = users;
    byId("windows").textContent = windows;
    byId("stale").textContent = stale;
    byId("empty").hidden = rows.length > 0;
    byId("empty").textContent = latest.machines.length ? "No matching machines or accounts. Try another search or status." :
        received ? "Waiting for BarTab. Open a widget on this LAN with Usage API enabled." : "Discovering machines…";
    byId("range").textContent = rows.length ? (first + 1) + "–" + (first + visible.length) + " of " + rows.length + (rows.length === 1 ? " row" : " rows") : "0 rows";
    byId("pager").hidden = rows.length <= pageSize;
    byId("prev").disabled = page === 0;
    byId("next").disabled = first + pageSize >= rows.length;
}
function goToPage(value) {
    page = value;
    byId("viewport").scrollTop = 0;
    render();
}
byId("search").addEventListener("input", () => goToPage(0));
byId("status").addEventListener("change", () => goToPage(0));
byId("prev").addEventListener("click", () => goToPage(page - 1));
byId("next").addEventListener("click", () => goToPage(page + 1));
document.querySelector("thead").addEventListener("click", event => {
    const button = event.target.closest("[data-sort]");
    if (!button) return;
    const key = button.dataset.sort;
    direction = sort === key ? -direction : key === "seen" ? -1 : 1;
    sort = key;
    for (const th of document.querySelectorAll("thead th")) th.removeAttribute("aria-sort");
    button.parentElement.setAttribute("aria-sort", direction === 1 ? "ascending" : "descending");
    goToPage(0);
});
byId("rows").addEventListener("click", event => {
    const button = event.target.closest("[data-toggle]");
    if (!button) return;
    expanded = expanded === button.dataset.toggle ? null : button.dataset.toggle;
    render();
});
async function refresh() {
    const connection = byId("connection"), notice = byId("notice");
    try {
        const response = await fetch("/api/fleet", {cache: "no-store", signal: AbortSignal.timeout(8000)});
        if (!response.ok) throw Error("HTTP " + response.status);
        latest = await response.json();
        received = true;
        render();
        notice.hidden = !latest.discovery_error;
        notice.textContent = latest.discovery_error;
        connection.dataset.live = String(!latest.discovery_error);
        connection.textContent = latest.discovery_error ? "Discovery paused" : "Live discovery";
        byId("updated").textContent = "Updated " + new Date().toLocaleTimeString();
    } catch {
        if (received) render();
        connection.dataset.live = "false";
        connection.textContent = "Disconnected";
        notice.hidden = false;
        notice.textContent = received ? "Dashboard connection lost. Showing the last received view." :
            "Could not load fleet data. Retrying automatically.";
    } finally { window.setTimeout(refresh, 5000); }
}
refresh();

let historyRequest = 0;
let historyTimer;
const accountPicker = byId("history-account");
const chosenWindows = {codex: "Weekly", claude: "Weekly"};
const providerName = key => key === "codex" ? "Codex" : "Claude";
const palette = series => series.provider === "claude" && series.window.includes("Fable") ? "fable" : series.provider;
let selectedMonth = null;
let displayedMonth, currentMonth;

function monthParam(month) {
    return Math.floor(month / 12) + "-" + String(month % 12 + 1).padStart(2, "0");
}

function drawHistory(series, calendars) {
    const calendar = calendars[0];
    displayedMonth = calendar.month;
    currentMonth = calendar.current_month;
    byId("history-month").textContent = calendar.title;
    byId("previous-month").disabled = displayedMonth <= 1971 * 12;
    byId("next-month").disabled = displayedMonth >= currentMonth;
    const grid = node("div", "month-grid");
    for (const name of ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"])
        grid.append(node("span", "weekday", name));
    for (let i = 0; i < calendar.first_weekday; ++i) grid.append(node("span"));
    calendar.days.forEach(({future}, i) => {
        const cell = node("div", "calendar-day" + (future ? " future" : ""));
        cell.append(node("span", "", String(i + 1)));
        if (!future) series.forEach((s, j) => {
            const {burned, level, samples} = calendars[j].days[i];
            const amount = burned !== null ? burned + "%" : samples ? "Base" : "–";
            const band = node("strong", "heat-band " + palette(s) + (burned === null ? " heat-empty" : " heat-" + level));
            const name = providerName(s.provider) + " / " + s.window;
            band.append(node("span", "sr-only", name + " "), document.createTextNode(amount));
            band.title = name + " · " + (burned !== null ? amount + " used" : samples ? "First reading" : "No readings");
            cell.append(band);
        });
        grid.append(cell);
    });
    const legend = node("div", "heat-legend");
    for (const s of series) {
        const scale = node("div", "heat-scale " + palette(s));
        scale.append(node("span", "", providerName(s.provider)), node("small", "", "Less"));
        for (let i = 0; i <= 4; ++i) scale.append(node("i", "heat-" + i));
        scale.append(node("small", "", "More"));
        legend.append(scale);
    }
    byId("history-chart").replaceChildren(grid, legend,
        node("p", "calendar-note", "Percentages show observed allowance used in the dashboard host’s local time. A dash means no readings. Base marks the first reading."));
}

function historySelection(series) {
    const accounts = new Map();
    for (const s of series) {
        const key = JSON.stringify([s.source, s.user_id]);
        if (!accounts.has(key)) accounts.set(key, []);
        accounts.get(key).push(s);
    }
    const previous = accountPicker.value;
    accountPicker.replaceChildren(...Array.from(accounts, ([key, [s]]) => {
        const account = s.username && s.username !== s.user_id ? s.username + " (" + s.user_id + ")" : s.user_id;
        return new Option(s.device + " · " + account, key);
    }));
    if (accounts.has(previous)) accountPicker.value = previous;
    const windows = accounts.get(accountPicker.value) || [];
    const selected = [];
    for (const provider of providers) {
        const picker = byId(provider + "-window");
        const choices = windows.filter(s => s.provider === provider);
        picker.parentElement.hidden = !choices.length;
        if (!choices.length) continue;
        picker.replaceChildren(...choices.map(s => new Option(s.window, s.window)), new Option("Hidden", ""));
        if (!chosenWindows[provider] || choices.some(s => s.window === chosenWindows[provider]))
            picker.value = chosenWindows[provider];
        const active = choices.find(s => s.window === picker.value);
        picker.parentElement.className = active ? palette(active) : "inactive";
        if (active) selected.push(active);
    }
    return selected;
}

async function historyJson(path) {
    const response = await fetch(path, {cache: "no-store", signal: AbortSignal.timeout(8000)});
    if (!response.ok) throw Error("HTTP " + response.status);
    return response.json();
}
async function loadHistory() {
    clearTimeout(historyTimer);
    const request = ++historyRequest;
    const message = byId("history-message");
    try {
        const series = await historyJson("/api/history/series");
        if (request !== historyRequest) return;
        const selected = historySelection(series);
        const calendars = await Promise.all(selected.map(s => {
            const params = new URLSearchParams({series: s.id});
            if (selectedMonth !== null) params.set("month", monthParam(selectedMonth));
            return historyJson("/api/history/calendar?" + params);
        }));
        if (request !== historyRequest) return;
        document.querySelector(".calendar-nav").hidden = !selected.length;
        if (selected.length) {
            drawHistory(selected, calendars);
            message.textContent = calendars.some(c => c.days.some(d => d.samples)) ? "" : "No readings for the selected windows this month.";
        } else {
            message.textContent = series.length ? "Choose an allowance window to show usage." : "Waiting for an agent with recorded usage history.";
            byId("history-chart").replaceChildren();
        }
    } catch {
        if (request === historyRequest) {
            message.textContent = "Could not load usage history. Retrying automatically.";
            byId("history-chart").replaceChildren();
        }
    } finally {
        if (request === historyRequest) historyTimer = setTimeout(loadHistory, 30000);
    }
}
function selectView() {
    const history = location.hash === "#history";
    const reports = location.hash === "#reports";
    byId("live-view").hidden = history || reports;
    byId("history-view").hidden = !history;
    byId("reports-view").hidden = !reports;
    byId("reports-link").setAttribute("aria-current", reports ? "page" : "false");
    byId("live-link").setAttribute("aria-current", history || reports ? "false" : "page");
    byId("history-link").setAttribute("aria-current", history ? "page" : "false");
    clearTimeout(historyTimer);
    ++historyRequest;
    if (history) loadHistory();
}
accountPicker.addEventListener("change", loadHistory);
for (const provider of providers) {
    byId(provider + "-window").addEventListener("change", event => {
        chosenWindows[provider] = event.target.value;
        loadHistory();
    });
}
byId("previous-month").addEventListener("click", () => {
    selectedMonth = displayedMonth - 1;
    loadHistory();
});
byId("next-month").addEventListener("click", () => {
    const next = displayedMonth + 1;
    selectedMonth = next >= currentMonth ? null : next;
    loadHistory();
});
window.addEventListener("hashchange", selectView);
selectView();
