// Runs real OBS (headless, Xvfb, in the ts-obs-run container) with this plugin
// against a throwaway TangiStream (the restreamer repo's tools/web/preview.mjs:
// its own Postgres schema, a fake engine, never the live server) and takes
// screenshots of the dock: signed out, then signed in with a real API token,
// set up, "Add alerts to this scene" twice (added, then updated), Go live.
// Exits 1 unless the saved scene has the alerts Browser source, once.
//
//   node tools/obs-e2e.mjs <restreamer repo> <out dir>
// Needs: the plugin built in build_x86_64/, images ts-obs-build + ts-obs-run.
import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
import { execFileSync, spawn } from 'node:child_process';

const [repo, out] = process.argv.slice(2);
const plugin = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
fs.mkdirSync(out, { recursive: true });
const { startPreview } = await import(path.join(repo, 'tools/web/preview.mjs'));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// OBS's stream goes nowhere: the test is the plugin, not the ingest
process.env.INGEST_HOST = 'ingest.invalid';
const p = await startPreview();
console.log('test server', p.url);
// The plugin talks to the test server through this pass-through. A server without
// "alerts" in /api/v1/obs/profile (older than the alerts work) gets a stubbed one,
// so the dock's "Add alerts to this scene" is tested either way (the log says which).
const ALERTS_STUB = { url: `${p.url}/overlay/alerts?token=e2e-stub`, width: 1920, height: 1080, sourceName: 'TangiStream Alerts' };
let alertsFrom = null;
let profileAlerts = null;
const proxy = http.createServer(async (req, res) => {
  const chunks = [];
  for await (const c of req) chunks.push(c);
  const headers = { ...req.headers };
  delete headers.host;
  try {
    const r = await fetch(p.url + req.url, { method: req.method, headers, body: chunks.length ? Buffer.concat(chunks) : undefined, redirect: 'manual' });
    let body = Buffer.from(await r.arrayBuffer());
    if (req.url.startsWith('/api/v1/obs/profile') && r.status === 200) {
      const j = JSON.parse(body);
      alertsFrom = j.alerts ? 'server' : 'stub';
      j.alerts ??= ALERTS_STUB;
      profileAlerts = j.alerts;
      body = Buffer.from(JSON.stringify(j));
    }
    const out = {};
    r.headers.forEach((v, k) => { if (!['content-length', 'content-encoding', 'transfer-encoding', 'connection'].includes(k)) out[k] = v; });
    res.writeHead(r.status, { ...out, 'content-length': body.length });
    res.end(body);
  } catch (e) {
    res.writeHead(502).end(String(e));
  }
});
await new Promise((r) => proxy.listen(0, '127.0.0.1', r));
const server = `http://127.0.0.1:${proxy.address().port}`;
const home = fs.mkdtempSync('/tmp/ts-obs-home-');
const cfgDir = path.join(home, '.config/obs-studio/plugin_config/tangistream-obs');
const plugDir = path.join(home, '.config/obs-studio/plugins/tangistream-obs');
fs.mkdirSync(path.join(plugDir, 'bin/64bit'), { recursive: true });
fs.copyFileSync(path.join(plugin, 'build_x86_64/tangistream-obs.so'), path.join(plugDir, 'bin/64bit/tangistream-obs.so'));
fs.cpSync(path.join(plugin, 'data'), path.join(plugDir, 'data'), { recursive: true });
// FirstRun=true: OBS has run before, so no auto-configuration wizard over everything.
// The alerts Browser source starts CEF, whose GPU process can't run here: it gives up
// ("GPU process isn't usable. Goodbye.") and takes OBS down with it. What kept OBS up:
// Xvfb without MIT-SHM (Mesa's "Failed to attach to x11 shm"), plus no browser hardware
// acceleration (global.ini in OBS 31, not user.ini) and a bigger /dev/shm. CEF still
// dies at shutdown, after OBS has saved the scene this test reads.
fs.writeFileSync(path.join(home, '.config/obs-studio/user.ini'), '[General]\nFirstRun=true\n');
fs.writeFileSync(path.join(home, '.config/obs-studio/global.ini'), '[General]\nBrowserHWAccel=false\n');
fs.mkdirSync(cfgDir, { recursive: true });

// the dock's "Add alerts to this scene" once set up (under "Set up again" and its two-line note)
const ALERTS_XY = process.env.ALERTS_XY || '1109 318';

let obs;
async function runObs(name, waitMs, actions = '') {
  // the container shares the host network so the plugin reaches the test server
  obs = spawn('docker', ['run', '--rm', '--name', 'ts-obs-e2e', '--network', 'host', '--shm-size', '1g', '-v', `${home}:/root`, '-v', `${out}:/out`,
    '-e', `TANGISTREAM_SERVER=${server}`, 'ts-obs-run', 'bash', '-c',
    `Xvfb :99 -screen 0 1600x1000x24 -extension MIT-SHM >/dev/null 2>&1 & export DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1; sleep 1;
     obs --disable-shutdown-check --disable-updater >/out/${name}-obs.log 2>&1 & sleep ${waitMs / 1000};
     for i in 1 2 3; do xdotool key Escape 2>/dev/null; sleep 0.3; done; sleep 2;
     xwd -root -silent | convert xwd:- /out/${name}.png; ${actions}
     pkill obs; sleep 2`], { stdio: 'inherit' });
  await new Promise((r) => obs.on('exit', r));
}

try {
  await runObs('signed-out', 12000);
  // a real token through device sign-in, as the dock would get it
  const post = (u, body, headers = {}) => fetch(p.url + u, { method: 'POST', headers: { 'Content-Type': 'application/json', ...headers }, body: JSON.stringify(body) }).then((r) => r.json());
  const code = await post('/api/v1/device/code', { name: 'OBS e2e' });
  await post('/api/device/approve', { code: code.user_code }, { Cookie: p.cookie, Origin: p.url });
  const tok = await post('/api/v1/device/token', { device_code: code.device_code });
  if (!tok.access_token) throw new Error('no token: ' + JSON.stringify(tok));
  // OBS (root in the container) owns the folder now; keep what the plugin saved (dockShown)
  const f = path.join(cfgDir, 'config.json');
  const saved = JSON.parse(execFileSync('sudo', ['cat', f]).toString() || '{}');
  execFileSync('sudo', ['tee', f], { input: JSON.stringify({ ...saved, server, token: tok.access_token, username: 'john' }), stdio: ['pipe', 'ignore', 'inherit'] });
  await runObs('signed-in', 15000,
    // press "Set up OBS" (where the light's button sits), let the speed test and the profile switch run
    `xdotool mousemove 1109 166 click 1; sleep 14; xwd -root -silent | convert xwd:- /out/set-up.png;
     cp -r /root/.config/obs-studio/basic/profiles /out/profiles;
     xdotool mousemove ${ALERTS_XY} click 1; sleep 4; xwd -root -silent | convert xwd:- /out/alerts-added.png;
     xdotool mousemove ${ALERTS_XY} click 1; sleep 3; xwd -root -silent | convert xwd:- /out/alerts-updated.png;
     xdotool mousemove 1109 180 click 1; sleep 6; xwd -root -silent | convert xwd:- /out/go-live.png;`);
  // Go live: OBS starts sending (SRT to the dead test host) and the panel opens in the browser
  const log = fs.readFileSync(path.join(out, 'signed-in-obs.log'), 'utf8');
  console.log('OBS started SRT:', /mpegts muxer \/ libsrt/.test(log), '| panel opened:', log.includes(`launch '${server}/'`));
  // what the plugin wrote: the TangiStream profile next to the untouched original
  for (const f of execFileSync('sudo', ['find', path.join(out, 'profiles'), '-type', 'f']).toString().trim().split('\n')) console.log(f.slice(out.length));
  // the scene OBS saved on the way out: one Browser source on the alerts page, in the scene once
  const scenesDir = path.join(home, '.config/obs-studio/basic/scenes');
  const file = execFileSync('sudo', ['find', scenesDir, '-maxdepth', '1', '-name', '*.json']).toString().trim().split('\n')[0];
  const coll = JSON.parse(execFileSync('sudo', ['cat', file]).toString());
  const want = profileAlerts ?? ALERTS_STUB;
  const src = coll.sources.find((s) => s.name === want.sourceName);
  const items = coll.sources.filter((s) => s.id === 'scene').flatMap((s) => (s.settings.items || []).map((i) => ({ scene: s.name, ...i }))).filter((i) => i.name === want.sourceName);
  console.log(`alerts (${alertsFrom ?? 'no profile fetched'}):`, src ? { id: src.id, url: src.settings.url, width: src.settings.width, height: src.settings.height } : 'missing', '| in scenes:', items.map((i) => `${i.scene} bounds ${i.bounds_type}:${i.bounds?.x}x${i.bounds?.y}`));
  const okAlerts = src?.id === 'browser_source' && src.settings.url === want.url && src.settings.width === want.width && src.settings.height === want.height && items.length === 1;
  console.log(okAlerts ? 'PASS alerts source' : 'FAIL alerts source');
  if (!okAlerts) process.exitCode = 1;
  console.log('shots in', out);
} finally {
  try { execFileSync('docker', ['rm', '-f', 'ts-obs-e2e'], { stdio: 'ignore' }); } catch {}
  proxy.close();
  await p.stop();
  execFileSync('sudo', ['rm', '-rf', home]);
}
