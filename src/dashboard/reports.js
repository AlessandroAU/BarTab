"use strict";

// Kept independent of the DOM so reconciliation and exports share one tested model.
const FleetReport = (() => {
    const profileKey = p => JSON.stringify([p.device_id, p.user_id]);
    const timestamp = n => Number.isSafeInteger(n) && n > 0 && n < 8640000000000;
    const text = s => typeof s === "string" && s.trim().length > 0 && s.length <= 2000;
    function identity(user) {
        const result = user?.providers.codex.details?.account;
        const account = result?.account;
        const clean = value => text(value) ? value : null;
        const userId = clean(result?.userId), accountId = clean(user?.providers.codex.details?.usage?.accountId);
        const email = account?.type === "chatgpt" ? clean(account.email) : null;
        return {userId, accountId, email, workspace: clean(account?.workspaceName),
            key: userId && accountId ? JSON.stringify([userId, accountId]) : null};
    }
    function profiles(snapshot) {
        return snapshot.machines.flatMap(machine => (machine.usage?.users || []).map(user => ({
            machine, user, device_id: machine.usage.device_id, user_id: user.user_id
        })));
    }
    function build(snapshot, now, zone) {
        const date = new Intl.DateTimeFormat("en-AU", {timeZone: zone, dateStyle: "medium", timeStyle: "medium"});
        const day = new Intl.DateTimeFormat("en-CA", {timeZone: zone, year: "numeric", month: "2-digit", day: "2-digit"});
        const when = t => timestamp(t) ? date.format(new Date(t * 1000)) : "Unknown";
        const grouped = new Map();
        for (const p of profiles(snapshot)) {
            const id = identity(p.user);
            const key = id.key ? "account:" + id.key : "profile:" + profileKey(p);
            if (!grouped.has(key)) grouped.set(key, {profiles: []});
            grouped.get(key).profiles.push(p);
        }
        const groups = [...grouped.values()];
        const current = p => {
            const c = p.user.providers.codex;
            return p.machine.status === "online" && c.status === "ok" && timestamp(c.last_success_at) &&
                c.last_success_at <= now && now - c.last_success_at <= 2 * c.interval_seconds + 30;
        };
        const rows = groups.map(g => {
            const samples = g.profiles.slice().sort((a, b) =>
                (b.user.providers.codex.last_success_at || 0) - (a.user.providers.codex.last_success_at || 0));
            const candidates = samples.flatMap(p => {
                const c = p.user.providers.codex, weekly = c.windows?.find(w => /^weekly$/i.test(w.label));
                return weekly ? [{used: 100 - weekly.remaining_percent, reset: weekly.resets_at,
                    at: c.last_success_at, source: "CLI / " + p.device_id, fresh: current(p)}] : [];
            });
            candidates.sort((a, b) => Number(b.fresh) - Number(a.fresh) || (b.at || 0) - (a.at || 0));
            const reading = candidates[0];
            // Select one complete reset reading. Never add balances from duplicate sign-ins.
            const resetProfile = samples.find(p => current(p) && Number.isInteger(p.user.codex_resets?.available_count));
            const resets = resetProfile?.user.codex_resets;
            const expiries = resets?.available_count > 0 ? (resets.credits || [])
                .filter(c => c.status === "available" && c.expires_at > now).map(c => c.expires_at).sort((a, b) => a - b) : [];
            const id = identity(samples[0].user);
            const name = id.email || id.userId || samples[0].user.username || samples[0].user_id;
            const notes = [];
            if (samples.some(p => p.user.providers.codex.details_omitted)) notes.push("Extended CLI details exceeded the publication size limit");
            if (!id.key) notes.push("CLI user ID or account ID missing; profile kept separate to avoid merging workspaces");
            if (!reading) notes.push("No weekly usage reading");
            else if (!reading.fresh) notes.push("Usage retained or future-dated; not current");
            if (!resets) notes.push("No current CLI banked-reset balance; " +
                [...new Set(samples.map(p => p.machine.status + "/" + p.user.providers.codex.status))].join(", "));
            else {
                const details = (resets.credits || []).filter(c => c.status === "available");
                if (details.length !== resets.available_count || details.some(c => c.expires_at === undefined || (c.expires_at !== null && c.expires_at <= now)))
                    notes.push("Reset expiry coverage incomplete or awaiting refresh");
            }
            return {name, ...id, devices: [...new Set(samples.map(p => p.device_id + " / " + p.user_id))].join(", "), reading,
                count: resets?.available_count, expiries, resetAt: resetProfile?.user.providers.codex.last_success_at,
                resetSource: resetProfile?.device_id, notes};
        });
        rows.sort((a, b) => (a.reading?.reset || Infinity) - (b.reading?.reset || Infinity) || a.name.localeCompare(b.name));
        const verified = rows.filter(r => r.count !== undefined);
        const parts = Object.fromEntries(day.formatToParts(new Date(now * 1000)).map(p => [p.type, p.value]));
        const tomorrow = new Date(Date.UTC(+parts.year, +parts.month - 1, +parts.day + 1)).toISOString().slice(0, 10);
        const expiring = verified.flatMap(r => r.expiries.map(at => ({name: r.name, at, reading: r.reading})));
        const tomorrowExpiries = expiring.filter(e => day.format(new Date(e.at * 1000)) === tomorrow);
        const priorities = rows.filter(r => r.reading?.fresh && r.reading.used >= 90 &&
            r.expiries.some(t => t <= now + 86400));
        const summary = [
            `${rows.length} discovered account/profile rows. Matching CLI user IDs and account IDs are grouped across devices.`,
            `${rows.filter(r => r.reading?.fresh).length}/${rows.length} rows have current weekly usage readings.`,
            `${verified.length}/${rows.length} rows have current CLI banked-reset balances; ${rows.length - verified.length} unknown.`,
            `${verified.reduce((n, r) => n + r.count, 0)} banked resets across verified rows. ${tomorrowExpiries.length} known expiries tomorrow (${tomorrow}).`,
            `${snapshot.machines.length} discovered machines; ${snapshot.machines.filter(m => m.status === "online").length} online. Coverage includes discovered devices only.`
        ];
        if (snapshot.discovery_error) summary.push("Discovery warning: " + snapshot.discovery_error);
        summary.push("Profiles without both IDs may be duplicate sign-ins; totals including those profiles are not unique-account totals.");
        const pct = n => Math.round(n * 100) / 100 + "%";
        const identityCells = r => [r.email || "Unknown", r.userId || "Unknown", r.accountId || "Unknown", r.workspace || "Unknown", r.devices];
        const identityHeaders = ["Email", "User ID", "Account ID", "Workspace", "Device / local user ID"];
        const usage = rows.map(r => [...identityCells(r), r.reading ? pct(100 - r.reading.used) : "Unknown", when(r.reading?.reset),
            r.count === undefined ? "Unknown" : String(r.count), r.reading ?
                `${r.reading.source} / ${when(r.reading.at)} / ${r.reading.fresh ? "Current" : "Retained"}` : "Unknown",
            r.count === undefined ? "Unknown" : `${r.resetSource} / ${when(r.resetAt)}`]);
        const expiryRows = verified.filter(r => r.expiries.length).sort((a, b) => a.expiries[0] - b.expiries[0] || a.name.localeCompare(b.name));
        const width = Math.max(1, ...expiryRows.map(r => r.expiries.length));
        const expiry = expiryRows.map(r => [...identityCells(r), ...Array.from({length: width}, (_, i) => i < r.expiries.length ? when(r.expiries[i]) : "—"),
            `${r.resetSource} / ${when(r.resetAt)}`]);
        return {title: "Discovered fleet" + " — Codex usage report", at: now, zone,
            snapshot: `Snapshot: ${when(now)} (${zone}). All report times use this zone.`, summary, rows,
            priorities: priorities.length ? "Expiry priorities (10% or less remaining and expiry within 24 hours): " + priorities.map(r => r.name).join(", ") + "." :
                "No verified expiry priorities within 24 hours with current remaining allowance at 10% or less.",
            tables: [
                {title: "Weekly usage — soonest reset first", headers: [...identityHeaders, "Remaining", "Weekly reset", "Banked resets", "Usage evidence", "CLI balance evidence"], rows: usage},
                {title: "Verified banked-reset expiry deadlines", headers: [...identityHeaders, ...Array.from({length: width}, (_, i) => "Expiry " + (i + 1)), "CLI evidence"], rows: expiry},
                {title: "Verification gaps and notes", headers: [...identityHeaders, "Details"], rows: rows.filter(r => r.notes.length).map(r => [...identityCells(r), r.notes.join("; ")])}
            ], notes: "Unknown does not mean zero resets or a signed-out account. Usage is the newest current weekly CLI reading; retained readings are labeled. CLI freshness follows its polling interval. Banked resets require a current CLI reading. Non-expiring credits are included in balances but have no deadline. Expiry details may be incomplete. This report reads cached data only; it does not run remote audits, change jobs or redeem resets."};
    }
    const escape = value => String(value).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
        .replace(/\\/g, "\\\\").replace(/([`*_[\]#|])/g, "\\$1").replace(/[\r\n]+/g, " ");
    function markdown(report) {
        const lines = ["# " + escape(report.title), "", escape(report.snapshot), "",
            ...report.summary.map(s => "- " + escape(s)), "", escape(report.priorities), ""];
        for (const t of report.tables) {
            lines.push("## " + t.title, "", "| " + t.headers.map(escape).join(" | ") + " |",
                "| " + t.headers.map(() => "---").join(" | ") + " |",
                ...t.rows.map(r => "| " + r.map(escape).join(" | ") + " |"), "");
        }
        return lines.concat(escape(report.notes), "").join("\n");
    }
    return {identity, build, markdown};
})();

if (typeof module !== "undefined") module.exports = FleetReport;
if (typeof document !== "undefined") {
    let generatedReport = null;
    let reportRequest = 0;
    byId("report-zone").value = Intl.DateTimeFormat().resolvedOptions().timeZone;
    const message = byId("report-message");
    function download(text, filename, type) {
        const url = URL.createObjectURL(new Blob([text], {type}));
        const link = node("a");
        link.href = url; link.download = filename;
        document.body.append(link); link.click(); link.remove();
        setTimeout(() => URL.revokeObjectURL(url), 1000);
    }
    function invalidate() {
        generatedReport = null;
        byId("report-export").disabled = true;
        byId("report-output").replaceChildren();
    }
    async function generateReport() {
        const request = ++reportRequest;
        invalidate();
        message.textContent = "Fetching fleet snapshot…";
        try {
            const response = await fetch("/api/fleet", {cache: "no-store", signal: AbortSignal.timeout(8000)});
            if (!response.ok) throw Error("HTTP " + response.status);
            const snapshot = await response.json();
            if (request !== reportRequest) return;
            generatedReport = FleetReport.build(snapshot, Math.floor(Date.now() / 1000), byId("report-zone").value.trim());
            const r = generatedReport, output = byId("report-output");
            output.append(node("h2", "", r.title), node("p", "", r.snapshot));
            const list = node("ul");
            r.summary.forEach(s => list.append(node("li", "", s)));
            output.append(list, node("p", "report-priorities", r.priorities));
            for (const [tableIndex, t] of r.tables.entries()) {
                output.append(node("h3", "", t.title));
                if (!t.rows.length) { output.append(node("p", "", "No rows to report.")); continue; }
                const scroll = node("div", "report-scroll");
                scroll.tabIndex = 0; scroll.setAttribute("role", "region"); scroll.setAttribute("aria-label", t.title);
                // Keep the full export schema, but group identity and evidence for the screen.
                const evidenceCount = tableIndex === 0 ? 2 : tableIndex === 1 ? 1 : 0;
                const end = t.headers.length - evidenceCount;
                const headers = ["Account", ...t.headers.slice(5, end)];
                const table = node("table", "report-table"), head = node("thead"), tr = node("tr"), body = node("tbody");
                const cols = node("colgroup");
                headers.forEach((h, i) => {
                    cols.append(node("col", i === 0 ? "report-account-col" :
                        tableIndex === 0 && i === 1 ? "report-number-col" : ""));
                    const th = node("th", tableIndex === 0 && [1, 3].includes(i) ? "report-number" : "", h);
                    th.scope = "col"; tr.append(th);
                });
                head.append(tr);
                t.rows.forEach((row, rowIndex) => {
                    const tr = node("tr"), account = node("th", "report-account");
                    account.scope = "row";
                    account.append(node("strong", "report-email", row[0]),
                        node("span", "report-id", "User ID: " + row[1]),
                        node("span", "report-id", "Account ID: " + row[2]));
                    if (row[3] !== "Unknown") account.append(node("span", "report-id", "Workspace: " + row[3]));
                    const details = node("details", "report-evidence");
                    details.append(node("summary", "", "Devices and readings"));
                    const evidence = node("dl");
                    evidence.append(node("dt", "", "Device / local user ID"), node("dd", "", row[4]));
                    for (let i = end; i < row.length; ++i)
                        evidence.append(node("dt", "", t.headers[i]), node("dd", "", row[i]));
                    details.append(evidence); account.append(details); tr.append(account);
                    row.slice(5, end).forEach((cell, i) => {
                        const numeric = tableIndex === 0 && [0, 2].includes(i);
                        const date = tableIndex === 1 || tableIndex === 0 && i === 1;
                        const td = node("td", numeric ? "report-number" : date ? "report-date" : "");
                        if (date) cell.split(", ").forEach(part => td.append(node("span", "", part)));
                        else td.textContent = cell;
                        if (tableIndex === 0 && i === 0 && r.rows[rowIndex].reading) {
                            const reading = r.rows[rowIndex].reading;
                            const meter = node("meter", "usage-meter report-meter" +
                                (!reading.fresh ? " report-meter-retained" : reading.used >= 90 ? " report-meter-low" : ""));
                            meter.min = 0; meter.max = 100;
                            meter.value = 100 - reading.used;
                            const label = "Weekly allowance remaining";
                            meter.setAttribute("aria-label", label + " for " + r.rows[rowIndex].name);
                            meter.title = cell + " " + label.toLowerCase() + (reading.fresh ? "" : " (retained reading)");
                            td.append(meter);
                        }
                        if (tableIndex === 0 && i === 0 && r.rows[rowIndex].reading) {
                            const fresh = r.rows[rowIndex].reading.fresh;
                            td.append(node("span", "report-freshness" + (fresh ? "" : " report-retained"),
                                fresh ? "Current" : "Retained"));
                        }
                        tr.append(td);
                    });
                    body.append(tr);
                });
                table.append(cols, head, body); scroll.append(table); output.append(scroll);
            }
            output.append(node("p", "", r.notes));
            byId("report-export").disabled = false;
            message.textContent = "Snapshot frozen. Reopen Reports for updated readings.";
        } catch (error) {
            if (request === reportRequest) message.textContent = "Could not generate report: " + error.message + ". Reopen Reports to retry.";
        }
    }
    byId("report-zone").addEventListener("change", () => {
        if (location.hash === "#reports") generateReport();
        else invalidate();
    });
    window.addEventListener("hashchange", () => {
        if (location.hash === "#reports") generateReport();
        else ++reportRequest;
    });
    byId("reports-link").addEventListener("click", () => {
        // A click on the selected tab does not emit hashchange.
        if (location.hash === "#reports") generateReport();
    });
    byId("report-export").addEventListener("click", () => {
        if (generatedReport) download(FleetReport.markdown(generatedReport), "fleet-report-" + generatedReport.at + ".md", "text/markdown;charset=utf-8");
    });
    if (location.hash === "#reports") generateReport();
}
