// Runs real OBS (headless, Xvfb, in the ts-obs-run container) with this plugin
// against a throwaway TangiStream (the restreamer repo's tools/web/preview.mjs:
// its own Postgres schema, a fake engine, never the live server) and takes
// screenshots of the dock: signed out, then signed in with a real API token,
// set up, the audio tracks step, "Add alerts to this scene" twice (added, then
// updated), Go live, and in a third run "Undo audio setup".
// OBS starts on a seeded profile "Mine" and scene collection (a mic, desktop
// audio on OBS's default all-six-tracks, a music file): the plugin must leave
// Mine's files byte for byte, keep track 1 on every source, add the role
// tracks, name them in the TangiStream profile, send them to the server, and
// put every source back exactly on Undo. Exits 1 on any failed check.
//
// --free: the Free plan instead (FREE_TIER=on, a streamer with no plan; needs a
// preview.mjs with `users`). Mine has a 2560x1440 canvas sent at 1280x720 30 fps:
// setup must leave TangiStream's profile at 1920x1080 60 fps, 6000 kbps CBR, 2 s
// keyframes; the dock must show the server's "waiting" words (OBS turned away
// for want of room) with See plans, and drop them once OBS is let in; then the
// streamer gets a plan and a re-setup puts 1280x720 30 fps back; last, on Free
// again with a 3440x1440 canvas, the output fits inside 1920x1080 (1920x804).
//
//   node tools/obs-e2e.mjs <restreamer repo> <out dir> [--free]
// Needs: the plugin built in build_x86_64/, images ts-obs-build + ts-obs-run.
import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
import { execFileSync, spawn } from 'node:child_process';

const [repo, out] = process.argv.slice(2).filter((a) => !a.startsWith('--'));
const FREE = process.argv.includes('--free');
// --free: the streamer the plugin signs in as (no plan once the admin takes their comp away)
const FREEBIE = { id: 'f7eef7eef7ee', username: 'freebie' };
const plugin = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
fs.mkdirSync(out, { recursive: true });
const { startPreview } = await import(path.join(repo, 'tools/web/preview.mjs'));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// OBS's stream goes nowhere: the test is the plugin, not the ingest
process.env.INGEST_HOST = 'ingest.invalid';
const p = await startPreview(FREE ? { env: { FREE_TIER: 'on' }, users: [FREEBIE] } : {});
console.log('test server', p.url);
const post = (u, body, headers = {}) => fetch(p.url + u, { method: 'POST', headers: { 'Content-Type': 'application/json', ...headers }, body: JSON.stringify(body) }).then((r) => r.json());
/** Free or not: the admin gives the streamer comp (everything) or takes it away (no plan = Free) */
const comp = (on) => post(`/api/admin/users/${FREEBIE.id}/comp`, { comp: on }, { Cookie: p.cookie, Origin: p.url });
if (FREE) await comp(false);
/** The cookie that approves the plugin's sign-in: the admin, or with --free the streamer with no plan */
async function approver() {
  if (!FREE) return p.cookie;
  const link = p.loginLink(FREEBIE.username);
  const r = await fetch(`${p.url}${link.slice(link.indexOf('/auth/once'))}`, { redirect: 'manual' });
  return (r.headers.getSetCookie?.() ?? []).map((c) => c.split(';')[0]).find((c) => c.startsWith('__Host-rs_session='));
}
const profiles = [];
// The plugin talks to the test server through this pass-through. A server without
// "alerts" in /api/v1/obs/profile (older than the alerts work) gets a stubbed one,
// so the dock's "Add alerts to this scene" is tested either way (the log says which).
const ALERTS_STUB = { url: `${p.url}/overlay/alerts?token=e2e-stub`, width: 1920, height: 1080, sourceName: 'TangiStream Alerts' };
let alertsFrom = null;
let profileAlerts = null;
// what the plugin sent to POST /api/v1/audio, and the answer
const audioPosts = [];
const proxy = http.createServer(async (req, res) => {
  const chunks = [];
  for await (const c of req) chunks.push(c);
  const headers = { ...req.headers };
  delete headers.host;
  try {
    const r = await fetch(p.url + req.url, { method: req.method, headers, body: chunks.length ? Buffer.concat(chunks) : undefined, redirect: 'manual' });
    let body = Buffer.from(await r.arrayBuffer());
    if (req.url === '/api/v1/audio' && req.method === 'POST') audioPosts.push({ status: r.status, sent: JSON.parse(Buffer.concat(chunks)), got: JSON.parse(body) });
    if (req.url.startsWith('/api/v1/obs/profile') && r.status === 200) {
      const j = JSON.parse(body);
      profiles.push({ plan: j.plan ?? 'paid', video: j.video, encoder: j.encoder });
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
fs.writeFileSync(path.join(home, '.config/obs-studio/user.ini'),
  '[General]\nFirstRun=true\n\n[Basic]\nProfile=Mine\nProfileDir=Mine\nSceneCollection=Mine\nSceneCollectionFile=Mine\n');
// the streamer's own setup, with settings nobody else would have: none of it may change
const obsDir = path.join(home, '.config/obs-studio');
const mineDir = path.join(obsDir, 'basic/profiles/Mine');
fs.mkdirSync(mineDir, { recursive: true });
// (--free: a 1440p canvas, so Free's 1080p output is a real scale-down with the canvas's shape)
const CANVAS = FREE ? [2560, 1440] : [1920, 1080];
const MINE_FILES = {
  'basic.ini': `[General]\nName=Mine\n\n[Output]\nMode=Simple\n\n[SimpleOutput]\nVBitrate=4321\nABitrate=192\nRecFormat2=mkv\n\n[AdvOut]\nTrack2Name=My commentary\nRecTracks=3\n\n[Video]\nBaseCX=${CANVAS[0]}\nBaseCY=${CANVAS[1]}\nOutputCX=1280\nOutputCY=720\nFPSCommon=30\n`,
  'service.json': JSON.stringify({ type: 'rtmp_custom', settings: { server: 'rtmp://mine.example/live', key: 'my-own-key' } }),
};
for (const [f, c] of Object.entries(MINE_FILES)) fs.writeFileSync(path.join(mineDir, f), c);
// the scene collection every profile shares: what the audio step changes (and must undo)
const UUID = { desk: '0e0e0e0e-0000-4000-8000-000000000001', mic: '0e0e0e0e-0000-4000-8000-000000000002', music: '0e0e0e0e-0000-4000-8000-000000000003', scene: '0e0e0e0e-0000-4000-8000-000000000004' };
const MASKS = { desk: 255, mic: 1, music: 1 }; // desktop audio on OBS's default (every track)
const src = (id, name, uuid, mixers, settings = {}) => ({ id, versioned_id: id, name, uuid, settings, mixers, volume: 1.0, enabled: true, muted: false, flags: 0 });
fs.mkdirSync(path.join(obsDir, 'basic/scenes'), { recursive: true });
fs.writeFileSync(path.join(obsDir, 'basic/scenes/Mine.json'), JSON.stringify({
  name: 'Mine', current_scene: 'Scene', current_program_scene: 'Scene', scene_order: [{ name: 'Scene' }],
  DesktopAudioDevice1: src('pulse_output_capture', 'Desktop Audio', UUID.desk, MASKS.desk, { device_id: 'default' }),
  AuxAudioDevice1: src('pulse_input_capture', 'Mic/Aux', UUID.mic, MASKS.mic, { device_id: 'default' }),
  sources: [
    src('scene', 'Scene', UUID.scene, 0, { id_counter: 1, custom_size: false, items: [{ name: 'Spotify music', source_uuid: UUID.music, id: 1, visible: true, locked: false, pos: { x: 0, y: 0 }, scale: { x: 1, y: 1 }, rot: 0, align: 5, bounds_type: 0, bounds_align: 0, bounds: { x: 0, y: 0 } }] }),
    src('ffmpeg_source', 'Spotify music', UUID.music, MASKS.music, { local_file: '', looping: true }),
  ],
  groups: [], transitions: [], modules: {},
}));
fs.writeFileSync(path.join(home, '.config/obs-studio/global.ini'), '[General]\nBrowserHWAccel=false\n');
fs.mkdirSync(cfgDir, { recursive: true });

// fixed spots in the 1600x1000 screen (dock on the right; checked against the screenshots):
// "Add alerts to this scene" once set up (under "Set up again" and its note), the audio
// page's Apply, and "Undo audio setup" (on a fresh start: no notes above it)
const ALERTS_XY = process.env.ALERTS_XY || '1109 372';
const APPLY_XY = process.env.APPLY_XY || '1063 920';
const UNDO_XY = process.env.UNDO_XY || '1109 450';
// --free: the light's "See plans" (where its Set up OBS was) and "Set up again" (under Go live)
const PLANS_XY = process.env.PLANS_XY || '1109 166';
const SETUP_AGAIN_XY = process.env.SETUP_AGAIN_XY || '1109 250';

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

/** The lines only in a (-) or only in b (+) */
function lineDiff(a, b) {
  const A = a.split('\n'), B = b.split('\n');
  return ['', ...A.filter((l) => !B.includes(l)).map((l) => `  - ${l}`), ...B.filter((l) => !A.includes(l)).map((l) => `  + ${l}`)].join('\n');
}

function check(what, ok, more = '') {
  console.log(`${ok ? 'PASS' : 'FAIL'} ${what}${more}`);
  if (!ok) process.exitCode = 1;
}

/** Each seeded source's track mask, from the scene collection OBS saved on the way out */
function readMasks() {
  const c = JSON.parse(execFileSync('sudo', ['cat', path.join(obsDir, 'basic/scenes/Mine.json')]).toString());
  const all = [c.DesktopAudioDevice1, c.AuxAudioDevice1, ...c.sources].filter(Boolean);
  return Object.fromEntries(Object.entries(UUID).filter(([k]) => k !== 'scene').map(([k, u]) => [k, all.find((s) => s.uuid === u)?.mixers]));
}
/** The alerts Browser source as OBS saved it (sound through OBS, monitoring, tracks) */
function readAlerts() {
  const c = JSON.parse(execFileSync('sudo', ['cat', path.join(obsDir, 'basic/scenes/Mine.json')]).toString());
  const s = c.sources.find((x) => x.name === (profileAlerts ?? ALERTS_STUB).sourceName);
  return s && { reroute: s.settings.reroute_audio, monitoring: s.monitoring_type, mixers: s.mixers };
}

/** A profile's basic.ini values, and its streamEncoder.json */
function readProfile(name) {
  const ini = execFileSync('sudo', ['cat', path.join(obsDir, `basic/profiles/${name}/basic.ini`)]).toString();
  const sections = {};
  let cur = '';
  for (const l of ini.split('\n')) {
    const m = l.match(/^\[(.+)\]$/);
    if (m) cur = m[1];
    else if (l.includes('=')) (sections[cur] ??= {})[l.slice(0, l.indexOf('='))] = l.slice(l.indexOf('=') + 1);
  }
  const enc = JSON.parse(execFileSync('sudo', ['cat', path.join(obsDir, `basic/profiles/${name}/streamEncoder.json`)]).toString());
  return { ini: sections, enc };
}
/** What the dock's light said, in order (the plugin logs every change: "light: …") */
const lights = (name) => [...fs.readFileSync(path.join(out, `${name}-obs.log`), 'utf8').matchAll(/light: (.*)$/gm)].map((m) => m[1]);

/** The Free plan: setup at Twitch's size, the waiting words on the light, then a plan and setup again */
async function freeRun() {
  // the light's "Set up OBS"; the audio page follows (Apply, then "Use them anyway")
  await runObs('free-set-up', 15000,
    `xdotool mousemove 1109 166 click 1; sleep 14; xwd -root -silent | convert xwd:- /out/free-set-up.png;
     xdotool mousemove ${APPLY_XY} click 1; sleep 4; xdotool key Return; sleep 3; xwd -root -silent | convert xwd:- /out/free-audio-applied.png;`);
  const free = readProfile('TangiStream');
  const v = free.ini.Video, freeProfile = profiles.at(-1);
  console.log('profile sent:', JSON.stringify(freeProfile));
  console.log('Free: TangiStream [Video]', v, '| Rescale', free.ini.AdvOut?.Rescale, '| streamEncoder', free.enc, '| kept', free.ini.TangiStream);
  check('the server sent a Free profile', freeProfile?.plan === 'free' && freeProfile.video?.outputHeight === 1080 && freeProfile.encoder?.bitrateKbps === 6000);
  check('Free: canvas untouched', v.BaseCX === String(CANVAS[0]) && v.BaseCY === String(CANVAS[1]));
  check('Free: output 1920x1080 (the canvas scaled down)', v.OutputCX === '1920' && v.OutputCY === '1080');
  check('Free: 60 fps', (v.FPSType ?? '0') === '0' && v.FPSCommon === '60');
  check('Free: no stream rescale', (free.ini.AdvOut?.Rescale ?? 'false') === 'false');
  check('Free: 6000 kbps CBR, 2 s keyframes', free.enc.bitrate === 6000 && free.enc.rate_control === 'CBR' && free.enc.keyint_sec === 2);
  check('Free: the output before is kept', /"Video\/OutputCX":"1280"/.test(free.ini.TangiStream?.OutputBeforeFree ?? ''));
  check('Free: setup says so', lights('free-set-up').length > 0 && /Free: 1920x1080 at 60 fps/.test(fs.readFileSync(path.join(out, 'free-set-up-obs.log'), 'utf8')));

  // OBS turned away for want of room (the engine's SRT refusal: status waitingMs), until it's let in
  const turnedAway = setInterval(() => p.engine.setWaiting(FREEBIE.id, Date.now()), 1000);
  const letIn = setTimeout(() => {
    clearInterval(turnedAway);
    p.engine.setWaiting(FREEBIE.id, null);
    p.engine.setInput(FREEBIE.id, { connected: true, tracks: 6 });
  }, 34000);
  await runObs('free-waiting', 15000,
    `xdotool mousemove ${PLANS_XY} click 1; sleep 3; sleep 18; xwd -root -silent | convert xwd:- /out/free-let-in.png;`);
  clearInterval(turnedAway);
  clearTimeout(letIn);
  const said = lights('free-waiting');
  const busyAt = said.indexOf('TangiStream is busy right now');
  console.log('light:', said);
  check('the light says the waiting words', busyAt >= 0 && !said.slice(0, busyAt + 1).some((l) => /couldn't reach|doesn't see it/.test(l)));
  check('the light drops them once OBS is let in', busyAt >= 0 && said.length > busyAt + 1 && said.at(-1) !== 'TangiStream is busy right now');
  const log = fs.readFileSync(path.join(out, 'free-waiting-obs.log'), 'utf8');
  check('See plans opens the Plan tab', log.includes(`launch '${server}/?settings=plan'`));

  // a plan now: setup again ("Set up again" under Go live), then Apply on the audio page
  p.engine.setInput(FREEBIE.id, { connected: false, tracks: 0 });
  await comp(true);
  await runObs('paid-again', 15000,
    `xdotool mousemove ${SETUP_AGAIN_XY} click 1; sleep 14; xwd -root -silent | convert xwd:- /out/paid-set-up.png;
     xdotool mousemove ${APPLY_XY} click 1; sleep 4; xwd -root -silent | convert xwd:- /out/paid-audio.png;`);
  const paid = readProfile('TangiStream');
  console.log('paid: TangiStream [Video]', paid.ini.Video, '| streamEncoder', paid.enc, '| kept', paid.ini.TangiStream);
  check('the server sent a paid profile', profiles.at(-1)?.plan === 'paid');
  check('paid again: the output before Free is back', paid.ini.Video.OutputCX === '1280' && paid.ini.Video.OutputCY === '720' && paid.ini.Video.FPSCommon === '30');
  check('paid again: nothing kept any more', !paid.ini.TangiStream?.OutputBeforeFree);
  check('paid again: the speed test\'s bitrate (above Free\'s 6000)', paid.enc.bitrate > 6000 && paid.enc.rate_control === 'CBR');

  // an ultrawide canvas on Free: inside Twitch's 1920x1080, its shape kept (not 2580x1080)
  const tsIni = path.join(obsDir, 'basic/profiles/TangiStream/basic.ini');
  execFileSync('sudo', ['sed', '-i', 's/^BaseCX=.*/BaseCX=3440/; s/^BaseCY=.*/BaseCY=1440/', tsIni]);
  await comp(false);
  await runObs('free-ultrawide', 15000,
    `xdotool mousemove ${SETUP_AGAIN_XY} click 1; sleep 14; xwd -root -silent | convert xwd:- /out/free-ultrawide.png;
     xdotool mousemove ${APPLY_XY} click 1; sleep 4;`);
  const wide = readProfile('TangiStream');
  console.log('Free, ultrawide: TangiStream [Video]', wide.ini.Video, '| streamEncoder', wide.enc);
  check('Free: ultrawide canvas untouched', wide.ini.Video.BaseCX === '3440' && wide.ini.Video.BaseCY === '1440');
  check('Free: ultrawide output 1920x804 (inside 1920x1080)', wide.ini.Video.OutputCX === '1920' && wide.ini.Video.OutputCY === '804');
  check('Free: ultrawide 60 fps, 6000 kbps', wide.ini.Video.FPSCommon === '60' && wide.enc.bitrate === 6000);
  for (const [f, seed] of Object.entries(MINE_FILES)) {
    const now = execFileSync('sudo', ['cat', path.join(mineDir, f)]).toString();
    check(`Mine/${f} byte-identical to the seed`, now === seed, now === seed ? '' : lineDiff(seed, now));
  }
}

try {
  await runObs('signed-out', 12000);
  // a real token through device sign-in, as the dock would get it
  const code = await post('/api/v1/device/code', { name: 'OBS e2e' });
  await post('/api/device/approve', { code: code.user_code }, { Cookie: await approver(), Origin: p.url });
  const tok = await post('/api/v1/device/token', { device_code: code.device_code });
  if (!tok.access_token) throw new Error('no token: ' + JSON.stringify(tok));
  // OBS (root in the container) owns the folder now; keep what the plugin saved (dockShown)
  const f = path.join(cfgDir, 'config.json');
  const saved = JSON.parse(execFileSync('sudo', ['cat', f]).toString() || '{}');
  execFileSync('sudo', ['tee', f], { input: JSON.stringify({ ...saved, server, token: tok.access_token, username: FREE ? FREEBIE.username : 'john' }), stdio: ['pipe', 'ignore', 'inherit'] });
  if (FREE) {
    await freeRun();
    console.log('shots in', out);
  } else {
  await runObs('signed-in', 15000,
    // press "Set up OBS" (where the light's button sits), let the speed test and the profile switch run;
    // the audio page follows: Apply, then "Use them anyway" (the default button) in the warning
    `xdotool mousemove 1109 166 click 1; sleep 14; xwd -root -silent | convert xwd:- /out/set-up.png;
     xdotool mousemove ${APPLY_XY} click 1; sleep 4; xwd -root -silent | convert xwd:- /out/audio-warning.png;
     xdotool key Return; sleep 3; xwd -root -silent | convert xwd:- /out/audio-applied.png;
     cp -r /root/.config/obs-studio/basic/profiles /out/profiles;
     xdotool mousemove ${ALERTS_XY} click 1; sleep 4; xwd -root -silent | convert xwd:- /out/alerts-added.png;
     xdotool mousemove ${ALERTS_XY} click 1; sleep 3; xwd -root -silent | convert xwd:- /out/alerts-updated.png;
     xdotool mousemove 1109 180 click 1; sleep 6; xwd -root -silent | convert xwd:- /out/go-live.png;`);
  const applied = readMasks();
  const alertsAudio = readAlerts();
  await runObs('undo', 12000, `xdotool mousemove ${UNDO_XY} click 1; sleep 3; xwd -root -silent | convert xwd:- /out/audio-undone.png;`);
  const undone = readMasks();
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
  check('alerts source', okAlerts);
  // its sound reaches OBS's mixer (else it's on no track and never on stream), the streamer hears
  // it (monitor and output = 2), and with the audio step done it's on track 6 only (+ track 1 as it was)
  console.log('alerts audio:', alertsAudio);
  check('alerts sound through OBS, monitored', alertsAudio?.reroute === true && alertsAudio?.monitoring === 2);
  check('alerts on the Alerts track', alertsAudio && (alertsAudio.mixers & 0x3e) === 0x20);

  // non-destructive: the streamer's own profile, byte for byte
  // (OBS rewrites a profile it switches away from, defaults and all: the plugin puts Mine's back)
  for (const [f, seed] of Object.entries(MINE_FILES)) {
    const now = execFileSync('sudo', ['cat', path.join(mineDir, f)]).toString();
    check(`Mine/${f} byte-identical to the seed`, now === seed, now === seed ? '' : lineDiff(seed, now));
  }
  check('Mine has no streamEncoder.json', !fs.existsSync(path.join(mineDir, 'streamEncoder.json')));
  const tsIni = execFileSync('sudo', ['cat', path.join(obsDir, 'basic/profiles/TangiStream/basic.ini')]).toString();
  const ini = (k) => tsIni.match(new RegExp(`^${k}=(.*)$`, 'm'))?.[1];
  const names = [1, 2, 3, 4, 5, 6].map((n) => ini(`Track${n}Name`) ?? '');
  console.log('TangiStream profile track names:', names, '| StreamMultiTrackAudioMixes', ini('StreamMultiTrackAudioMixes'));
  check('track names in the TangiStream profile', names[0] === 'Full mix' && names[1] === 'Mic' && names[2] === 'Game' && names[3] === 'Music' && ini('StreamMultiTrackAudioMixes') === '63');
  // the audio step: track 1 as it was on every source, the role's track added
  // (desktop audio was on every track, so "Use them anyway" set tracks 2-6 to Game only)
  const WANT = { mic: MASKS.mic | 0x2, desk: (MASKS.desk & ~0x3e) | 0x4, music: MASKS.music | 0x8 };
  console.log('mixers  seeded', MASKS, '| applied', applied, '| want', WANT, '| undone', undone);
  check('track 1 untouched', Object.keys(MASKS).every((k) => (applied[k] & 1) === (MASKS[k] & 1)));
  check('role tracks added', Object.keys(WANT).every((k) => applied[k] === WANT[k]));
  check('undo puts every mask back', Object.keys(MASKS).every((k) => undone[k] === MASKS[k]));
  // the panel got the names and roles (the test server's answer is the saved audio)
  const sentAudio = audioPosts.at(-1);
  console.log('POST /api/v1/audio:', JSON.stringify(sentAudio));
  check('server got the track names + roles', sentAudio?.status === 200 && sentAudio.sent.tracks?.slice(0, 4).join() === 'Full mix,Mic,Game,Music' &&
    sentAudio.sent.roles?.join() === 'off,voice,game,music,off,off' && sentAudio.got.audio?.tracks?.[1] === 'Mic');
  // the alerts joining track 6 tells the panel too
  check('server got the Alerts track', audioPosts.length === 2 && sentAudio?.sent.tracks?.[5] === 'Alerts');
  console.log('shots in', out);
  }
} finally {
  try { execFileSync('docker', ['rm', '-f', 'ts-obs-e2e'], { stdio: 'ignore' }); } catch {}
  proxy.close();
  await p.stop();
  execFileSync('sudo', ['rm', '-rf', home]);
}
