# TangiStream for OBS

The free OBS plugin for [TangiStream](https://tangistream.com), a TangiSoft product: stream once
from OBS, go live on Twitch, YouTube, Kick, TikTok and more, each with its own audio mix and a
real vertical layout.

A **TangiStream** dock in OBS:

1. **Sign in** with a code: no stream keys to copy.
2. **Set up OBS** in one click: it tests your upload, then sets the TangiStream server (SRT),
   the best encoder your machine has (NVENC, AMD, Quick Sync, Apple, else x264), CBR at a bitrate
   your connection can carry, 2 s keyframes and every audio track. It works on its own
   **TangiStream** profile (a copy of yours), so your own profile stays as it was, byte for
   byte (OBS rewrites a profile it switches away from; the plugin puts your file back).
   **Back to my old setup** switches OBS to the profile you came from, and
   **Use the TangiStream profile** comes back.
   On the **Free plan** (the profile says `plan: "free"`) TangiStream sends OBS's own video to
   Twitch as is, so setup also sets OBS's output to what Twitch takes: inside 1920x1080 with your
   canvas's shape (never above it; an ultrawide 3440x1440 is 1920x804) at 60 fps, 6000 kbps CBR,
   2 s keyframes. The output you had before is
   kept in the TangiStream profile, and setting up again on a paid plan puts it back.
3. **Audio tracks**: SRT carries 6 audio tracks and TangiStream mixes them per platform. One row
   per audio source with a suggested role (Mic 2, Game 3, Music 4, Discord 5, Alerts/Other 6);
   Apply ticks each source's track, names the tracks in the TangiStream profile and sends the
   names and roles to TangiStream (`POST /api/v1/audio`). Track 1 (the full mix your own
   profile streams and records) is never changed. Track checkboxes live in the scene collection,
   which every profile shares, so every source's checkboxes are saved first and
   **Undo audio setup** puts them back exactly. If sources already use tracks 2-6 (OBS ticks all
   six on a new source) it asks first: use them anyway, only name the tracks, or skip.
4. **One light** says what matters in plain words: ready, live on Twitch and Kick, your upload is
   dropping frames, OBS couldn't reach TangiStream, a platform is having trouble. A Free stream
   TangiStream had no room for says so (the server's words, `outputs.waiting`) with **See plans**,
   not "check your internet". Each change of the light is in OBS's log (`light: …`).
5. **Where to go live** + **one button**: Go live (picks the places, then starts OBS), End stream.
6. **Add alerts to this scene**: puts your TangiStream alerts in the scene you're editing as a
   Browser source (the page from `/api/v1/obs/profile` → `alerts`), fitted to the canvas and
   selected so you can drag it. Pressing it again refreshes the page address and size.

## Build

Uses the [OBS plugin template](https://github.com/obsproject/obs-plugintemplate) (OBS 31, Qt 6,
C++17). GitHub Actions builds Windows, macOS and Linux on every push.

Linux, locally in a container (Ubuntu 24.04 + the OBS PPA):

```sh
docker build -t ts-obs-build -f tools/Dockerfile.build tools
docker run --rm -v $PWD:/src -w /src ts-obs-build cmake --preset ubuntu-ci-x86_64 -DENABLE_CCACHE=OFF
docker run --rm -v $PWD:/src -w /src ts-obs-build cmake --build build_x86_64
```

`tools/obs-e2e.mjs` runs real OBS headless with the plugin against a throwaway TangiStream
(never the live one) and screenshots the dock: signed out, signed in, set up, the audio step,
alerts, Go live, Undo audio setup. OBS starts on a seeded profile "Mine" and scene collection; it
checks Mine's files are byte-identical afterwards, track 1 untouched and the role tracks added on
every source, the track names in the TangiStream profile, the names and roles the server got,
every mask back after Undo, and the alerts Browser source with its sound through OBS, monitored and
on the Alerts track (stubbing `alerts` in the profile when
the test server is older than that). `--free` runs the Free plan instead (`FREE_TIER=on`, a
streamer with no plan; needs the restreamer repo's preview.mjs with `users`): a 1440p canvas set
up at 1920x1080 60 fps, 6000 kbps CBR, 2 s keyframes; the light's waiting words and See plans
(`/?settings=plan`), gone once OBS is let in; then a plan and a re-setup put the old output back;
then Free again on a 3440x1440 canvas: 1920x804 (inside 1920x1080).
Dock clicks are fixed screen spots (`ALERTS_XY`, `APPLY_XY`, `UNDO_XY`, `PLANS_XY`,
`SETUP_AGAIN_XY` override them): check the screenshots after a dock layout change.

`TANGISTREAM_SERVER=http://localhost:8177` points the plugin at a test server.

## License

GPL-2.0-or-later (it links OBS). © 2026 TangiSoft.

## Signing (Windows)

The DLL and the installer are signed in CI with Azure Trusted (Artifact) Signing, the same
account as TangiSoft's LeyMaps tray app: account `leymaps-signing` (Central US), profile
`leymaps-public`, publisher `Harlan Milton` (individual validation), app registration
`leymaps-signing-ci`. Repo variables hold the ids; the secret `AZURE_CLIENT_SECRET` is this
repo's own client secret on that app registration (made 2026-12-03, **expires about 2027-12-03**:
make a new one in Entra and update the secret before then, or Windows builds fail).
`SIGNING_ENABLED=true` turns it on; CI then checks every signature (valid, timestamped, the
right publisher).
