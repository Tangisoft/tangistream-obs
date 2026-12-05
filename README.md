# TangiStream for OBS

The free OBS plugin for [TangiStream](https://tangistream.com), a TangiSoft product: stream once
from OBS, go live on Twitch, YouTube, Kick, TikTok and more, each with its own audio mix and a
real vertical layout.

A **TangiStream** dock in OBS:

1. **Sign in** with a code: no stream keys to copy.
2. **Set up OBS** in one click: it tests your upload, then sets the TangiStream server (SRT),
   the best encoder your machine has (NVENC, AMD, Quick Sync, Apple, else x264), CBR at a bitrate
   your connection can carry, 2 s keyframes and every audio track. It works on its own
   **TangiStream** profile (a copy of yours), so your own profile stays as it was.
3. **One light** says what matters in plain words: ready, live on Twitch and Kick, your upload is
   dropping frames, OBS couldn't reach TangiStream, a platform is having trouble.
4. **Where to go live** + **one button**: Go live (picks the places, then starts OBS), End stream.
5. **Add alerts to this scene**: puts your TangiStream alerts in the scene you're editing as a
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
(never the live one) and screenshots the dock: signed out, signed in, set up, alerts, Go live.
It checks the saved scene for the alerts Browser source (stubbing `alerts` in the profile when
the test server is older than that).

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
