const assert = require('node:assert/strict');
const {build, identity, markdown} = require('../src/dashboard/reports.js');
const now = Date.parse('2026-12-02T00:43:00Z') / 1000;
function machine(device, overrides = {}) {
    return {status: 'online', usage: {device_id: device, users: [{user_id: '1000', username: 'local-user',
        providers: {codex: {status: 'ok', interval_seconds: 60, last_success_at: now - 10,
            windows: [{label: 'Weekly', remaining_percent: 1, resets_at: now + 1000}],
            details: {account: {userId: 'user-1', account: {type: 'chatgpt', email: 'member@example.com', workspaceName: 'Team'}},
                usage: {accountId: 'account-1'}}, ...overrides}},
        codex_resets: {available_count: 2, credits: [{status: 'available', expires_at: now + 3600},
            {status: 'available', expires_at: now + 86400}]}}]}};
}
const snapshot = {machines: [machine('linux'), machine('windows')]};
let r = build(snapshot, now, 'Australia/Brisbane');
assert.equal(r.rows.length, 1);
assert.equal(r.rows[0].count, 2, 'Do not sum duplicate balances');
assert.equal(r.rows[0].email, 'member@example.com');
assert.equal(r.rows[0].userId, 'user-1');
assert.equal(r.rows[0].accountId, 'account-1');
assert.match(markdown(r), /member@example.com/);
assert.match(markdown(r), /user-1/);
assert.match(markdown(r), /account-1/);
assert.doesNotMatch(markdown(r), /Admin|Premium|Standard|roster/);
assert.match(r.priorities, /member@example.com/);
assert.match(r.summary.join(), /1 known expiries tomorrow/);
for (const table of r.tables) for (const row of table.rows) assert.equal(row.length, table.headers.length);
const second = snapshot.machines[1].usage.users[0].providers.codex.details;
second.account.account.workspaceName = 'Renamed workspace';
assert.equal(build(snapshot, now, 'UTC').rows.length, 1, 'Workspace display names do not affect identity');
second.usage.accountId = 'account-2';
assert.equal(build(snapshot, now, 'UTC').rows.length, 2, 'Same email in separate accounts must not merge');
second.usage.accountId = null;
assert.equal(build(snapshot, now, 'UTC').rows.length, 2);
second.usage.accountId = 'account-1'; second.account.userId = 'user-2';
assert.equal(build(snapshot, now, 'UTC').rows.length, 2, 'Different users in one account remain separate');
r = build({machines: [machine('legacy', {details: undefined})]}, now, 'UTC');
assert.equal(r.rows[0].email, null);
assert.match(r.rows[0].notes.join(), /ID missing/);
r = build({machines: [machine('stale', {last_success_at: now - 1000})]}, now, 'UTC');
assert.equal(r.rows[0].count, undefined);
assert.equal(r.rows[0].reading.fresh, false);
const zero = machine('zero'); zero.usage.users[0].codex_resets = {available_count: 0};
assert.equal(build({machines: [zero]}, now, 'UTC').rows[0].count, 0);
assert.equal(build({machines: []}, now, 'UTC').rows.length, 0);
assert.throws(() => build(snapshot, now, 'Not/AZone'));
assert.equal(identity(null).userId, null);
second.account.account.email = '<script>|bad@example.com';
assert.ok(!markdown(build(snapshot, now, 'UTC')).includes('<script>'));
console.log('CLI report identity, deduplication, freshness and export checks passed.');
