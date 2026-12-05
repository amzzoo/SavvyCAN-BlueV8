// 来自 Temple test/quiet.test.js（amzzoo/temple main），只改了 quiet.mjs 的路径（同一文件夹）。
// #446 scripts/quiet.mjs：成功只印一行、失败印失败的测试、结束码照传、完整记录存档、印出来的遮掉钥匙
import { test } from 'node:test';
import assert from 'node:assert';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { spawnSync } from 'node:child_process';

const Q = path.join(path.dirname(fileURLToPath(import.meta.url)), 'quiet.mjs');
const tmp = () => fs.mkdtempSync(path.join(os.tmpdir(), 'quiet-'));

// 假命令结束要用 process.exitCode = N，不要用 process.exit(N)：stdout 接管道时是非同步写的，马上 exit 会丢掉还没写完的输出
// （2026-12-02 CI run 46976707989：印了 300 多行只收到 229 行，摘要没了，测试时好时坏）
function runQuiet(script, extra = []) {
  const d = tmp();
  const f = path.join(d, 'cmd.mjs');
  fs.writeFileSync(f, script);
  const r = spawnSync(process.execPath, [Q, '--name', 't', ...extra, '--', process.execPath, f], { encoding: 'utf8', env: { ...process.env, QUIET_DIR: path.join(d, 'logs') } });
  const logs = fs.readdirSync(path.join(d, 'logs'));
  return { ...r, log: fs.readFileSync(path.join(d, 'logs', logs[0]), 'utf8'), lines: r.stdout.trim().split('\n') };
}

const NODE_OK = `for (let i = 0; i < 500; i++) console.log('▶ noise ' + i);
console.log('ℹ tests 3'); console.log('ℹ pass 3'); console.log('ℹ fail 0'); console.log('ℹ skipped 1'); console.log('ℹ duration_ms 12');`;

test('成功：只印一行摘要（tests / pass / fail），完整输出在记录档里', () => {
  const r = runQuiet(NODE_OK);
  assert.strictEqual(r.status, 0);
  assert.strictEqual(r.lines.length, 1);
  assert.match(r.lines[0], /^ok t · tests 3 pass 3 fail 0 skipped 1 · [\d.]+s · 完整记录 .+\.log$/);
  assert.match(r.log, /noise 499/);
  assert.ok(r.stdout.length < 300, `印了 ${r.stdout.length} 字`);
});

test('失败：结束码照传，印 FAIL 和「✖ failing tests」那一段，不印其他噪声', () => {
  const r = runQuiet(`for (let i = 0; i < 300; i++) console.log('noise ' + i);
console.log('ℹ tests 2'); console.log('ℹ pass 1'); console.log('ℹ fail 1');
console.log(''); console.log('✖ failing tests:'); console.log(''); console.log('test at test/a.test.js:3:1');
console.log('✖ 灯台满了要拒绝 (2ms)'); console.log('  AssertionError: 1 !== 2'); process.exitCode = 7;`);
  // AssertionError 印在 stdout，跟真的 node --test 一样。印到 stderr 的话，两条管道谁先到不一定：Windows 上 stderr 先到，
  // 落在「✖ failing tests」那一段前面，摘要里就没有它（2026-12-03 本机连续 5 次失败，CI 的 Linux 上是过的）
  assert.strictEqual(r.status, 7);
  assert.match(r.lines[0], /^FAIL（结束码 7） t · tests 2 pass 1 fail 1/);
  assert.ok(r.stdout.includes('✖ 灯台满了要拒绝'));
  assert.ok(r.stdout.includes('AssertionError: 1 !== 2'));
  assert.doesNotMatch(r.stdout, /noise/);
});

test('失败但没有测试摘要：印最后 --lines 行；太多就截断并说还有几行', () => {
  const r = runQuiet(`for (let i = 0; i < 100; i++) console.log('line ' + i); process.exitCode = 3;`, ['--lines', '5']);
  assert.strictEqual(r.status, 3);
  assert.match(r.lines[0], /^FAIL（结束码 3） t · 100 行输出/);
  assert.deepStrictEqual(r.lines.slice(1), ['line 95', 'line 96', 'line 97', 'line 98', 'line 99']);
  const many = runQuiet(`console.log('ℹ fail 1'); console.log('✖ failing tests:'); for (let i = 0; i < 20; i++) console.log('✖ t' + i); process.exitCode = 1;`, ['--lines', '4']);
  assert.strictEqual(many.lines.length, 6);
  assert.match(many.lines[5], /还有 16 行/);
});

test('成功时 --tail N 也印最后 N 行', () => {
  const r = runQuiet(`console.log('a'); console.log('b'); console.log('c');`, ['--tail', '2']);
  assert.deepStrictEqual(r.lines.slice(1), ['b', 'c']);
});

test('印出来的片段遮掉像钥匙的字串，记录档照原样', async () => {
  const { redact } = await import(pathToFileURL(Q).href);
  const tok = 'ghp_' + 'A'.repeat(36);
  assert.strictEqual(redact(`token ${tok} x`), 'token [已遮] x');
  assert.strictEqual(redact('AKIA' + 'B'.repeat(16)), '[已遮]');
  assert.strictEqual(redact('Authorization: Bearer abc.def'), 'Authorization: Bearer [已遮]');
  assert.strictEqual(redact('-----BEGIN OPENSSH PRIVATE KEY-----\nxyz\n-----END OPENSSH PRIVATE KEY-----'), '[已遮]');
  const r = runQuiet(`console.log('${tok}'); process.exitCode = 1;`);
  assert.doesNotMatch(r.stdout, /ghp_A/);
  assert.match(r.log, /ghp_A/);
});
