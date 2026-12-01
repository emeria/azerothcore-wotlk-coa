# coa-home

Build files for the `home` branch: the server that runs at home, built from this fork.

- `external-modules.json`: the modules that live in other repos, each pinned to a commit. The pins match what the live server runs (CoA Server Manager update 0.261125.124).
- `patches/`: patches for two of those modules. The dungeon-clear one comes from Corfirean/coa-server-build, unchanged. `coa-playerbots-bot-storage.patch` is home's own, for mod-coa-playerbots (Companions): a bot no longer swaps a ring for one it can't wear, and potion refills are skipped when the bags are full (coa-home-server#26). SQUID (mod-playerbots) is pinned to our fork emeria/mod-playerbots, branch `home`, which holds its CoA patch as a commit along with our fixes. Playerbot Characters (mod-pbc) is pinned to our fork emeria/mod-pbc, branch `home`, the same way: the CoA patch from Corfirean/coa-server-build as a commit, the home change that keeps the LLM from answering a real player's whisper to a random bot while CoA Live answers it (coa-home-server#37), and party chat from game facts (coa-home-server#96). `external-modules.json` holds their SHA-256. The repo's `.gitignore` ignores `*.patch`, so add new ones with `git add -f`.
- `Prepare-ExternalModules.ps1`: fetches each pinned repo into `C:\wow-server\coa\src\<repo>-<sha8>`, applies its patch, and joins it into `modules\` with a junction. With `-Stable` (the build queue's source tree only) each repo lives in `<repo>-stable` and is moved to the pinned commit in place, so a pin change recompiles only the files that differ.
- `Configure-HomeBuild.ps1`: configures a build with the flags from `.github/workflows/coa-bots-build.yml`, using the Ninja Multi-Config generator (`-Generator 'Visual Studio 17 2022'` for the old setup).
- `VsEnv.ps1`: loads the Visual Studio compiler environment and finds `ninja.exe` for the two scripts above and below.
- `Build-Home.ps1`: builds it. While worldserver is running it builds at below-normal priority with half the cores, so the live world keeps its tick rate. An explicit `-Jobs` sets the cap and applies with or without a worldserver, since an uncapped build can run the PC out of memory; with no `-Jobs` and the server stopped it builds at full speed. `-FullSpeed` keeps normal priority and skips the default cap (an explicit `-Jobs` still caps), `-DryRun` prints the command. It builds only for the build queue or with `-Manual` (see "One build at a time").

## Build

```powershell
pwsh -NoProfile -File coa-home\Prepare-ExternalModules.ps1 -Stable
pwsh -NoProfile -File coa-home\Configure-HomeBuild.ps1 -Build C:\wow-server\coa\build
pwsh -NoProfile -File coa-home\Build-Home.ps1 -Build C:\wow-server\coa\build -Manual
```

### One build at a time

Builds are started by the build queue in emeria/coa-home-server (`queue\README.md` there): 20 minutes after the last merge to `home` it builds the batch here, puts it on Emeria Test Realm and tells each issue what to test. A chat merges and doesn't build (coa-home-server#110).

`Build-Home.ps1` enforces that with a lock file for the whole PC, `C:\wow-server\coa\build.lock`, which records who holds it:

- Started by the queue, which holds the lock, it builds.
- Started while anything else holds the lock, it refuses and names the holder (exit code 3).
- Started with no lock held, it refuses unless `-Manual` is passed; then it takes the lock for the length of the build. Use `-Manual` only when the owner asked for that build.

A lock whose process has ended is dropped. `-DryRun` needs no lock.

Don't run `cmake --build` directly on the server PC while the server is up. It starts a compiler on every core and the world lags (coa-home-server#46).

Output: `C:\wow-server\coa\build\bin\Release\worldserver.exe` and `authserver.exe`.

Needs Visual Studio Build Tools 2022 with the "C++ CMake tools for Windows" component (it ships `ninja.exe`; a `ninja.exe` on the path works too), CMake, Boost 1.87 (`C:\local\boost_1_87_0`), OpenSSL 3 (`C:\Program Files\OpenSSL-Win64`) and the MySQL 8.4 client (`C:\tools\mysql\current`).

That builds the primary clone in `C:\wow-server\coa\build`, for a build the owner asked for by hand.

The build that goes to the test realm and to live is the build queue's (emeria/coa-home-server#299): the queue's own worktree of this repo, `C:\wow-server\coa\queue-source`, checked out at the batch commit and built in `C:\wow-server\coa\queue-build`. It only recompiles what changed since the last batch. Before 2026-12-01 the queue built the primary clone, and a `git pull` there during a build mixed commits into one build. The queue's worktree is locked; don't check it out, edit it or remove it. A chat's own worktree runs the prepare script without `-Stable` and configures its own build folder, which is a full build every time.

### The switch to Ninja (2026-11-29)

Builds up to and including `a978a91b90` (live since 2026-11-29 12:59) were made with the Visual Studio generator (MSBuild) and per-commit module folders; a pin change to SQUID recompiled the whole module, about 40 minutes. From the next build of the permanent folder on, the generator is Ninja Multi-Config and the modules are in `-stable` folders.

A build folder keeps the generator it was configured with. To move one over, delete it and configure again; that build is a full one, and the ones after it are incremental. `--config Release` and the `bin\Release` output folder are unchanged.

First Ninja build of the permanent folder: `45613f75f7b6`, built 2026-11-29 15:01 to 16:01 (a full build: about 50 minutes throttled beside the live server for the first 2,500 of 3,325 steps, then 9.9 minutes at full speed with the server stopped). It ran on Emeria Test Realm first and went live at 16:28 the same day. The Visual Studio build folder it replaced is kept as `C:\wow-server\coa\build-vs-20261129` until the owner says it can go.

## Moving a pin

Change the `sha` in `external-modules.json` and run the prepare script again. It fetches the new commit into a new folder and moves the junction, or with `-Stable` moves the stable folder to it in place. If a patch no longer applies, take the new one from coa-server-build and update `patchSha256`.

mod-coa-playerbots (CoA Companions) and mod-playerbots (SQUID) are both compiled in. Only one may be enabled at run time; the Manager refuses to start the server with both on.
