// #446：安静地跑一个命令，省额度。完整输出存成档，只印必要的：
//   成功：一行（node --test 的话带 tests / pass / fail / skipped / 秒数）+ 完整记录的路径
//   失败：FAIL、真实的结束码、失败的测试（node --test 的「✖ failing tests」那一段；没有就印最后几行），最多 --lines 行，加完整记录的路径
// 结束码照原样传回，不因为过滤掩盖失败；印出来的片段遮掉看起来像钥匙的字串（完整记录在本机，照原样）。
// 不全局替换 Bash / gh / npm：要省就明着用这个命令（npm run test:q）。
// 用法：node scripts/quiet.mjs [--name 名字] [--lines 40] [--tail 0] -- <命令> [参数…]
//   --tail N：成功时也印最后 N 行（默认 0）
//   记录放 QUIET_DIR；没有就放 $CLAUDE_JOB_DIR/tmp/quiet；再没有就放系统暂存档夹的 quiet/
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

// 遮掉常见钥匙的样子：GitHub token、AWS access key、私钥段、Authorization 标头
const SECRET = [/\bgh[pousr]_[A-Za-z0-9]{20,}\b/g, /\bgithub_pat_[A-Za-z0-9_]{20,}\b/g, /\bAKIA[0-9A-Z]{16}\b/g,
  /-----BEGIN [A-Z ]*PRIVATE KEY-----[\s\S]*?(-----END [A-Z ]*PRIVATE KEY-----|$)/g, /(authorization:\s*(bearer|token)\s+)\S+/gi];
export const redact = (s) => SECRET.reduce((t, re) => t.replace(re, (m, p1) => (typeof p1 === 'string' && /authorization/i.test(p1) ? `${p1}[已遮]` : '[已遮]')), s);

// 从完整输出算摘要：回传 { counts, failing }（counts 读不到是 null）
export function summarize(text) {
  const lines = text.replace(/\x1b\[[0-9;]*m/g, '').split(/\r?\n/);
  const counts = {};
  for (const l of lines) {
    const m = /^(?:ℹ|#)\s+(tests|pass|fail|cancelled|skipped|todo|duration_ms)\s+([\d.]+)\s*$/.exec(l.trim());
    if (m) counts[m[1]] = Number(m[2]);
  }
  const i = lines.findIndex((l) => /^✖ failing tests:?\s*$/.test(l.trim()));
  const failing = i >= 0 ? lines.slice(i + 1).filter((l) => l.trim()) : [];
  while (lines.length && !lines[lines.length - 1].trim()) lines.pop();
  return { counts: Object.keys(counts).length ? counts : null, failing, lines };
}

export function report({ name, code, ms, text, logFile, maxLines = 40, tail = 0 }) {
  const { counts, failing, lines } = summarize(text);
  const c = counts ? ` · tests ${counts.tests ?? '?'} pass ${counts.pass ?? '?'} fail ${counts.fail ?? '?'}${counts.skipped ? ` skipped ${counts.skipped}` : ''}` : ` · ${lines.length} 行输出`;
  const head = `${code === 0 ? 'ok' : `FAIL（结束码 ${code}）`} ${name}${c} · ${(ms / 1000).toFixed(1)}s · 完整记录 ${logFile}`;
  let body = [];
  if (code !== 0) body = failing.length ? failing : lines.slice(-maxLines);
  else if (tail > 0) body = lines.slice(-tail);
  if (body.length > maxLines) body = [...body.slice(0, maxLines), `…（还有 ${body.length - maxLines} 行，看完整记录）`];
  return redact([head, ...body].join('\n'));
}

function quoteArg(a) { return /^[\w@%+=:,./\\*-]+$/.test(a) ? a : `"${a.replace(/"/g, '\\"')}"`; }

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const argv = process.argv.slice(2);
  const opt = { name: '', lines: 40, tail: 0 };
  while (argv.length && argv[0].startsWith('--')) {
    const k = argv.shift();
    if (k === '--') break;
    const v = argv.shift();
    if (k === '--name') opt.name = v; else if (k === '--lines') opt.lines = Number(v); else if (k === '--tail') opt.tail = Number(v);
    else { console.error(`quiet：不认识的参数 ${k}`); process.exit(2); }
  }
  if (!argv.length) { console.error('用法：node scripts/quiet.mjs [--name 名字] [--lines 40] [--tail 0] -- <命令> [参数…]'); process.exit(2); }
  const name = opt.name || path.basename(argv[0]);
  const dir = process.env.QUIET_DIR || (process.env.CLAUDE_JOB_DIR ? path.join(process.env.CLAUDE_JOB_DIR, 'tmp', 'quiet') : path.join(os.tmpdir(), 'quiet'));
  fs.mkdirSync(dir, { recursive: true });
  const logFile = path.join(dir, `${name.replace(/[^\w.-]+/g, '_')}-${new Date().toISOString().replace(/[:.]/g, '-')}.log`);
  const out = fs.openSync(logFile, 'w');
  const chunks = [];
  const t0 = Date.now();
  // shell：npm 在 Windows 是 .cmd、测试档的 glob 在 Linux 靠 shell 展开；只跑我们自己写的命令
  const p = spawn(argv.map(quoteArg).join(' '), { shell: true, stdio: ['inherit', 'pipe', 'pipe'], windowsHide: true });
  const take = (d) => { chunks.push(d); fs.writeSync(out, d); };
  p.stdout.on('data', take);
  p.stderr.on('data', take);
  p.on('error', (e) => take(Buffer.from(`quiet：起不来：${e.message}\n`)));
  p.on('close', (code, sig) => {
    fs.closeSync(out);
    const real = code ?? (sig ? 1 : 1);
    console.log(report({ name, code: real, ms: Date.now() - t0, text: Buffer.concat(chunks).toString('utf8') + (sig ? `\n被信号 ${sig} 结束\n` : ''), logFile, maxLines: opt.lines, tail: opt.tail }));
    process.exit(real);
  });
}
