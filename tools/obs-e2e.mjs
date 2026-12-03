// Runs real OBS (headless, Xvfb, in the ts-obs-run container) with this plugin
// against a throwaway TangiStream (the restreamer repo's tools/web/preview.mjs:
// its own Postgres schema, a fake engine, never the live server) and takes
// screenshots of the dock: signed out, then signed in with a real API token.
//
//   node tools/obs-e2e.mjs <restreamer repo> <out dir>
// Needs: the plugin built in build_x86_64/, images ts-obs-build + ts-obs-run.
import fs from 'node:fs';
import path from 'node:path';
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
const home = fs.mkdtempSync('/tmp/ts-obs-home-');
const cfgDir = path.join(home, '.config/obs-studio/plugin_config/tangistream-obs');
const plugDir = path.join(home, '.config/obs-studio/plugins/tangistream-obs');
fs.mkdirSync(path.join(plugDir, 'bin/64bit'), { recursive: true });
fs.copyFileSync(path.join(plugin, 'build_x86_64/tangistream-obs.so'), path.join(plugDir, 'bin/64bit/tangistream-obs.so'));
fs.cpSync(path.join(plugin, 'data'), path.join(plugDir, 'data'), { recursive: true });
// FirstRun=true: OBS has run before, so no auto-configuration wizard over everything
fs.writeFileSync(path.join(home, '.config/obs-studio/user.ini'), '[General]\nFirstRun=true\n');
fs.mkdirSync(cfgDir, { recursive: true });

let obs;
async function runObs(name, waitMs, actions = '') {
  // the container shares the host network so the plugin reaches the test server
  obs = spawn('docker', ['run', '--rm', '--name', 'ts-obs-e2e', '--network', 'host', '-v', `${home}:/root`, '-v', `${out}:/out`,
    '-e', `TANGISTREAM_SERVER=${p.url}`, 'ts-obs-run', 'bash', '-c',
    `Xvfb :99 -screen 0 1600x1000x24 >/dev/null 2>&1 & export DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1; sleep 1;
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
  execFileSync('sudo', ['tee', f], { input: JSON.stringify({ ...saved, server: p.url, token: tok.access_token, username: 'john' }), stdio: ['pipe', 'ignore', 'inherit'] });
  await runObs('signed-in', 15000,
    // press "Set up OBS" (where the light's button sits), let the speed test and the profile switch run
    `xdotool mousemove 1109 166 click 1; sleep 14; xwd -root -silent | convert xwd:- /out/set-up.png;
     cp -r /root/.config/obs-studio/basic/profiles /out/profiles;
     xdotool mousemove 1109 273 click 1; sleep 6; xwd -root -silent | convert xwd:- /out/go-live.png;`);
  // Go live armed every picked place on the server before starting OBS
  const outs = await fetch(p.url + '/api/v1/outputs', { headers: { Authorization: `Bearer ${tok.access_token}` } }).then((r) => r.json());
  console.log('on air after Go live:', outs.jobs.filter((j) => j.dest).map((j) => `${j.id}=${j.onAir}`).join(' '));
  // what the plugin wrote: the TangiStream profile next to the untouched original
  for (const f of execFileSync('sudo', ['find', path.join(out, 'profiles'), '-type', 'f']).toString().trim().split('\n')) console.log(f.slice(out.length));
  console.log('shots in', out);
} finally {
  try { execFileSync('docker', ['rm', '-f', 'ts-obs-e2e'], { stdio: 'ignore' }); } catch {}
  await p.stop();
  execFileSync('sudo', ['rm', '-rf', home]);
}
