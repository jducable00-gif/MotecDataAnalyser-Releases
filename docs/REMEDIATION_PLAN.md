# Remediation Plan — MotecDataAnalyser

**Purpose:** a step-by-step, verifiable path for an agent to clean the defects found in the
full deep code survey. Three iterations: **P0** (silent feature loss + memory unsafety),
**P1** (wrong numbers, latent bugs, unenforced config), **P2** (hygiene, docs, dead code).

**Baseline commit:** `ae01298` — *fix(corner): segment corners by |latG| peaks, not threshold crossings*

> **Status (as of the last commit on `advanced`):** **all P0, P1 and P2 tasks are complete.**
> 36 commits since the baseline, one per task (a few tasks landed as two commits where a fix
> and its harness were separable). `scripts\build.ps1` prints `BUILD OK`; `scripts\run_tests.ps1`
> reports **19/19** harnesses passing. Deviations from the plan are recorded inline in each task
> section — notably P1-5 step 5 (resolved as a documented inventory, mapping rows left
> unchanged), P2-2 (the orphans were untracked, so deleted from disk, not `git rm`'d), P2-3
> (the three docs were restored rather than deleted) and P2-7 (harness names shipped as
> `mapping_sink_parity` and `release_info`, not `mapping_dispatch_parity` / `self_update`).

> **Before you start:** the working tree at survey time was **dirty** (modified `HttpServer.cpp/.h`,
> `LdEncoder.cpp/.h`, `MotecSetupAnalyzer.h`, `README.md`, `RaceRoomLiveCapture.cpp`,
> `SessionRecorder.cpp`; deleted `docs/IMPLEMENTATION_PLAN_DIAGNOSTIC_ENGINE.md`,
> `docs/instructions_agent_IA_suspension_ACEVO.md`,
> `docs/specification_agent_diagnostic_multisignal_setup.md`).
> Commit or stash that state first so every fix below lands as an isolated, revertable change.

---

## Ground rules for every task

1. **One task = one commit.** Message prefix: `fix(diag):`, `fix(parser):`, `fix(live):`,
   `chore(repo):`, `docs:`. Include the file + symptom in the subject.
2. **Build before and after each task.** See [`.ai/skills/AGENTS.md`](../.ai/skills/AGENTS.md)
   for the toolchain; the app build is [`scripts/build.ps1`](../scripts/build.ps1)
   (packaging: `scripts/package.ps1`, release: `scripts/release.ps1`).
3. **Run the harness suite after every task:**
   ```powershell
   powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1
   ```
   8 harnesses: `pmr_decoder`, `pmr_feed`, `pmr_socket`, `report_json`, `tablet_server`,
   `comparison_engine`, `corner_analysis`, `corner_realfile`.
   Flags: `-Only <name>[,<name>...]` for a subset, `-SkipBuild` to reuse existing `.exe`s,
   `-TimeoutSec <n>` (default 180 per test; builds use 900). Per-test output is kept in
   `scripts\<name>.log`. Exit code 0 = all built and passed.
   `report_json` and `corner_realfile` need a sample `.ld`/`.ldx` under `data\samples\`,
   `samples\` or the repo root, and **skip silently otherwise** — always confirm they actually
   ran before treating a green suite as evidence.
4. **Do not reformat unrelated code.** This codebase has deliberate bcc32c workarounds
   (`latGRighther`, `phaseName.c_str()` locals before `snprintf`, CP1252 narrow literals).
5. **Corner segmentation must stay byte-identical** unless the task explicitly targets it
   (`g_thresholds.cornerEnabled` defaults to `false`).
6. **Never widen a fix into a refactor.** If a task says "add one line", add one line.

---

## Iteration P0 — silent feature loss and memory unsafety

**Exit criteria:** every detector can fire, every dispatched channel is reachable, no
out-of-bounds access, no double report, no data race, no use-after-free in self-update.
**All P0 tasks must land before P1.**

### P0-1 — `RearOversteerRule` never fetches `LatGAvg` (detector is dead)

- **File:** [`DiagnosticEngine.h`](../DiagnosticEngine.h) line **276**
- **As-is:**
  ```cpp
  double latG = 0.0;  // LatGAvg is required — checkChannelRequirements() already verified it
  ```
  The comment is wrong: `checkChannelRequirements()` only proves the alias is *available*,
  it does not write into this local. Line **279** then reads
  `if (oversteerPctExit < 25.0 || std::abs(latG) < 0.15) return {};` → always returns empty.
- **Fix:** mirror `FrontUndersteerRule` (lines **185-186**):
  ```cpp
  double latG = 0.0;
  provider.getValue(AnalysisAlias::LatGAvg, latG);
  ```
  Delete the misleading comment.
- **Test:** add a case to `scripts/test_comparison_engine.cpp` (it already exercises `diag::`
  rules and confidence labels). Build a `LapStats` with `oversteerPctExit >= 25` and
  `latG = 0.9`; assert the finding is non-empty. Then assert it is empty when `latG = 0.05`.
- **Verify:** `powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1 -Only comparison_engine`

### P0-2 — `CH_STEERANGLE` has no dispatch entry (file import loses all handling data)

- **File:** [`analyze_motec_setup.cpp`](../analyze_motec_setup.cpp)
  - enum member declared at line **126**, consumed at line **516**
    (`case CH_STEERANGLE: sampleSteer = value; currentLap.steerAngle.add(value); break;`)
  - `dispatchMap` starts at line **215**, lookup at **254-255**
- **As-is:** no key in `dispatchMap` maps to `CH_STEERANGLE`. On LD/LDX import
  `lap.steerAngle` stays empty → `sampleSteer` is NaN → `addHandlingSample()` rejects every
  row (it requires steer, yaw, latG **and** longG all finite) → no handling phases, no
  steer/yaw correlation, degraded camber and handling rules.
- **Fix:** add the MoTeC/LDX channel spellings to `dispatchMap` next to the existing
  `STEER`-adjacent entries. Use the **already-normalised** key form produced by
  `normalizeChannelName()` (uppercase, non-alphanumerics stripped) — inspect how
  `{"LSD_LOCKING_TORQUE", CH_LSD_LOCKING_TORQUE}` at line **227** is spelled and match it.
  Candidate source spellings to check against a real `.ld` channel list: `STEER`,
  `STEER_ANGLE`, `STEERING_ANGLE`, `STEERANG`.
- **Do not** invent keys: confirm each against a real file's channel inventory
  (`scripts/test_corner_realfile.cpp` takes a sample file via `TakesSample`).
- **Test:** extend the file-import harness (`report_json` or `corner_realfile`) to assert
  `lap.steerAngle.count() > 0` and that at least one handling phase is produced.
- **Verify:** `powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1 -Only report_json`
  (needs a sample file — see ground rule 3)

> **DONE (af50c0b) — the task was incomplete as written.** Two gaps, not one:
> 1. `dispatchMap` was missing `CH_STEERANGLE` → added `{"STEERANGLE", CH_STEERANGLE}`.
>    Only one key is needed: `resolveChannelKey()` already canonicalises `STEERING_POS`,
>    `STEER_ANGLE` and `STEERANGLE` to `STEERANGLE` via the generic alias table
>    (`RuleConfig.cpp:786-788`). Do **not** add the raw spellings to `dispatchMap`.
> 2. **New finding:** AMS2 `.ld` files carry yaw as `Angular Velocity Y` (rad/s, see
>    `docs/channels/AMS2_channels.md:90` and `Channel_Correspondence.md:59`), and no alias
>    mapped it — so `yawRate` was empty for *every* AMS2 file import and handling analysis
>    was dead there regardless of the steer fix. Added `ANGULAR_VELOCITY_Y` and `ANGVELY`
>    → `ROTY` to the generic alias table (same unit as `ROTY`, so `conversionForChannel`'s
>    rad/s→deg/s applies unchanged).
>
> Evidence: `corner_realfile` handling sample counts went from `steer=0 yaw=0` to
> `steer=63711 yaw=63711 latG=63711 longG=63711`; 144 checks / 0 failures; full suite 8/8.

### P0-3 — Out-of-bounds read in `DecodeMotecLd` on truncated files

- **File:** [`MotecToCSV.cpp`](../MotecToCSV.cpp)
  - loop guard line **135**: `while (block != 0 && block + 24 < data.size() && ...)`
  - widest read line **158**: `int decimalShift = ReadI16(data, start + 30);` → bytes `start+30`/`start+31`
  - name/unit `ReadText` calls read at `start+32` and `start+72`
- **Fix:** raise the guard to cover the widest field actually read. Introduce a named
  constant so the guard and the reads cannot drift apart:
  ```cpp
  // Widest fixed-offset field read from a block header (unit string at start+72, 40 bytes).
  const size_t kBlockHeaderBytes = 72 + 40;
  ```
  and use `block + kBlockHeaderBytes <= data.size()` in the loop condition. Keep the
  `visited` cycle guard unchanged. If a shorter header is legitimate for some block types,
  instead guard each individual read (`if (start + 32 > data.size()) continue;`) — but do
  **not** leave any read unguarded.
- **Test:** add a truncated-buffer case to `scripts/test_report_json.cpp`: feed a byte buffer
  whose last block ends at `+24`, `+28`, `+31`, `+40` and assert the decoder returns without
  reading past the end (run under a debug CRT / page-heap if available).
- **Verify:** `powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1 -Only report_json`
  (needs a sample file — see ground rule 3)

### P0-4 — Off-by-one write in the PMR bind-address conversion

- **File:** [`MotecSetupForm.cpp`](../MotecSetupForm.cpp) lines **3027-3030**
- **As-is:**
  ```cpp
  int len = WideCharToMultiByte(CP_UTF8, 0, bindAddrW.c_str(), -1, nullptr, 0, nullptr, nullptr); // includes NUL
  bindAddr.resize(len - 1);
  WideCharToMultiByte(CP_UTF8, 0, bindAddrW.c_str(), -1, &bindAddr[0], len, nullptr, nullptr);
  ```
  `len` (including NUL) is passed as the buffer size while the buffer is `len - 1` bytes →
  the terminating NUL is written at index `size()`.
- **Fix:** pass `len - 1` as the size argument and drop the NUL from the string:
  ```cpp
  bindAddr.resize(len - 1);
  WideCharToMultiByte(CP_UTF8, 0, bindAddrW.c_str(), -1, &bindAddr[0], len - 1, nullptr, nullptr);
  ```
  (`std::string` already NUL-terminates; do not resize to `len`.)
- **Verify:** rebuild, start a PMR capture with a non-empty bind address in the INI, confirm
  the socket binds and the status line is unchanged.

### P0-5 — Live report generated twice on stop

- **File:** [`MotecSetupForm.cpp`](../MotecSetupForm.cpp) inside `stopLiveCapture()`
  - safety net lines **3219-3222** (sets the latch)
  - unconditional tail lines **3236-3237**: `if (!isShuttingDown && !liveLaps.empty()) generateLiveReport();`
- **As-is:** the tail call ignores `liveRaceEndReportDone`, so a stop after a race produces
  two reports and two tablet publishes.
- **Fix:** make the tail respect the latch and keep the "no laps" message as the else-branch:
  ```cpp
  if (!isShuttingDown && !liveLaps.empty())
      generateLiveReport();
  ```
  becomes
  ```cpp
  if (!isShuttingDown && !liveLaps.empty() && !liveRaceEndReportDone)
      generateLiveReport();
  ```
  Do **not** clear the latch here — it is reset at connect (line **2862**).
- **Cross-check:** the other race-end triggers already latch correctly at lines **3624/3633**,
  **3766/3775**, **3889/3901**, **4012/4022**. Leave them alone.
- **Verify:** manual — start a live race capture, cross the line, then press Stop.
  `MemoSummary` must show exactly one report generation and the tablet must receive one payload.

### P0-6 — Data races in the live-capture plumbing

- **Files:** [`MotecSetupForm.h`](../MotecSetupForm.h) line **333**,
  [`MotecSetupForm.cpp`](../MotecSetupForm.cpp) lines **3375**, **3167**, **585**, and the
  `stopLiveCapture()` join handshake.
- **As-is:**
  - `__int64 liveEvoTornReads = 0;` (`MotecSetupForm.h:333`) is incremented on the capture
    thread (`MotecSetupForm.cpp:3375`) and read on the UI thread.
  - `stopCaptureThread` is already `std::atomic<bool>` (`MotecSetupForm.h:269`) — verify the
    loop condition in `captureThreadFunc()` reads it atomically and that no read happens
    under a stale assumption; the real gap is the counters.
  - `stopLiveCapture()` uses a fixed `sleep_for(10ms)` handshake before `join()`.
- **Fix:**
  1. Change the declaration to `std::atomic<__int64> liveEvoTornReads{0};` and use
     `liveEvoTornReads.fetch_add(1, std::memory_order_relaxed);` at line **3375**; read with
     `.load(std::memory_order_relaxed)` on the UI side.
  2. Audit the sibling counters read at the same site (`liveEvoPhysJumps`, `liveEvoGfxJumps`,
     `liveMeasuredHz`, `liveEvoFpsAvg`, `liveAdaptiveCounter`) — if any is written on the
     capture thread, make it atomic too. If it is UI-thread-only, add a one-line comment
     stating so.
  3. Replace the `sleep_for(10ms)` + conditional join with an unconditional `join()` guarded
     by `if (captureThread && captureThread->joinable())`, then `delete captureThread;
     captureThread = nullptr;`. Keep `stopCaptureThread = true;` before the join.
- **Verify:** rebuild; run an AC EVO capture for ~60 s, stop, restart, stop. No hang, no
  access violation, torn-read counter still prints.

### P0-7 — Detached self-update thread outlives the form; no integrity check on the download

- **File:** [`MotecSetupForm.cpp`](../MotecSetupForm.cpp) `startSelfUpdate()` lines **4528-4608**
  (the lambda ends with `}).detach();` at **4608**), plus [`ReleaseInfo.cpp`](../ReleaseInfo.cpp).
- **As-is:** the detached lambda captures `this` and writes `m_downloadReceived`,
  `m_downloadTotal`, `m_updateState`. If the form is destroyed mid-download those are
  use-after-free. Separately, the downloaded `MotecDataAnalyser.new.exe` is never hashed or
  signature-checked — integrity relies solely on TLS + GitHub.
- **Fix (lifetime):** move the mutable progress state into a heap-allocated block owned by a
  `std::shared_ptr` that the lambda captures **by value**, and have the form hold a
  `std::weak_ptr` to it. `ReleasePollTimer` then reads through the `weak_ptr` and shows
  nothing once the block is gone. Alternative, if you prefer minimal surgery: keep the
  members but store the thread as `std::thread updateThread` and `join()` it in the form's
  destructor / `FormClose` before `isShuttingDown` teardown. Pick one; do not do both.
- **Fix (integrity):** after the download completes and before the swap at line **4563**,
  compute a SHA-256 of `MotecDataAnalyser.new.exe` (CNG: `BCryptOpenAlgorithmProvider` +
  `BCryptHashData`, or `CryptDecodeObjectEx`-free `advapi32` path) and compare against a
  digest published alongside the release asset. If the release does not yet publish a digest,
  add a `sha256` field to the release body and parse it in `ReleaseInfo.cpp`; if absent, log
  a warning and **refuse** the swap rather than proceeding silently.
- **Verify:** manual — trigger an update, immediately close the window mid-download, confirm
  no crash. Then confirm a tampered `.new.exe` (flip one byte) is rejected and the app keeps
  running with `state=3`.

---

## Iteration P1 — wrong numbers, latent bugs, unenforced config

**Exit criteria:** no user-visible value is off by a unit factor; every threshold in the INI
is honoured or removed; the mapping contract validates usefully.

### P1-1 — `FrontUndersteerRule` evidence divides a g-value by 9.81

- **File:** [`DiagnosticEngine.h`](../DiagnosticEngine.h) gate line **190** (`std::abs(latG) < 0.2`),
  evidence line **219** (`std::abs(latG) / 9.81` formatted `"%.2f g"`).
- **Fact:** `LatGAvg` is fed from `lap.latG`, which is already in **g** everywhere
  (`conversionForChannel` divides m/s² by 9.80665). The displayed number is ~9.8× too small.
- **Fix:** print `std::abs(latG)` directly. Keep the gate at line **190** unchanged — it is
  already correct in g.
- **Test:** extend the P0-1 test to assert the evidence string contains the expected g value.

### P1-2 — `Thresholds::lsdHigh()` returns `lsdLowEvo`

- **File:** [`MotecSetupAnalyzer.h`](../MotecSetupAnalyzer.h) lines **284-286**
  ```cpp
  double lsdHigh(ChannelProfile profile) const {
      return (profile == ChannelProfile::AMS2) ? lsdHighAms2 : lsdLowEvo;
  }
  ```
- **Fix:** return `lsdHighEvo` in the non-AMS2 branch.
- **Then decide:** `lsdHigh(` currently has **zero call sites**, so `lsdHighEvo` (500.0) and
  `lsdHighAms2` (450.0) are dead today and the INI keys `LSD/HighEvo`, `LSD/HighAms2`
  (written at `MotecSetupForm.cpp:689/691`, read at `:870/872`) silently do nothing.
  Choose **one**:
  - **(a)** wire `AnalysisAlias::LsdTorqueAvg` (populated at `MotecSetupAnalyzer.h:2221` from
    `lap.lsdTorque`, dispatched at `analyze_motec_setup.cpp:549`) into a real rule that uses
    `lsdHigh()`/`lsdLow()`; or
  - **(b)** delete `lsdHigh()`, `lsdHighEvo`, `lsdHighAms2`, their INI read/write lines, and
    any settings-dialog fields.
  Record the choice in the commit message. Do not leave the accessor fixed but unused.

### P1-3 — Hardcoded magic numbers bypass the threshold system

- **File:** [`DiagnosticEngine.h`](../DiagnosticEngine.h) — understeer `30.0`/`70.0`,
  oversteer `25.0`/`60.0`, brake-torque gate `1.0`, lockup `3.0`, bumpstop `5.0`,
  TCS confounder `10.0`, ABS confounders `15.0`/`10.0`.
- **Fix:** add one `Thresholds` field per constant in [`MotecSetupAnalyzer.h`](../MotecSetupAnalyzer.h)
  (near the existing `confidenceLow/Medium/High` block at lines **269-271**), give each the
  current literal as its default so behaviour is unchanged, then:
  - read them in `DiagnosticEngine.h` via `g_thresholds.<name>`;
  - add the INI write in the `saveThresholds()` block (pattern at `MotecSetupForm.cpp:688-692`)
    and the matching read in `loadThresholds()` (pattern at `:869-873`), under a new
    `[Diagnostic]` section;
  - add fields to [`MotecSettingsForm`](../MotecSettingsForm.cpp) on the matching tab.
- **Verify:** change one value in `MotecDataAnalyser.thresholds.ini`, restart, confirm the
  detector's behaviour moves. `comparison_engine` already pins `confidenceMedium`/`confidenceHigh`
  defaults (`test_comparison_engine.cpp:867-868`) — add analogous default assertions.

### P1-4 — `ProfileName()` has no `ChannelProfile::R3e` case

- **File:** [`LiveChannelResolver.cpp`](../LiveChannelResolver.cpp) lines **340-347**
- **Fix:** add `case ChannelProfile::R3e: return "R3E";` using the exact profile key string
  used in `MotecDataAnalyser.mapping.json` (`"R3E"`).
- **Verify:** connect a RaceRoom capture; the live-table warning must print `R3E`, not `?`.

### P1-5 — Mapping contract has outgrown its validation (the headline finding)

- **Files:** [`LiveChannelResolver.cpp`](../LiveChannelResolver.cpp) `build()` lines **350-425**
  (dedupe on `rawName + "\x01" + alias`, `missingAliases.push_back` at **417**),
  `validate()` lines **436-476** (unbounded `missingReport` string),
  [`MotecDataAnalyser.mapping.json`](../MotecDataAnalyser.mapping.json) (1040 rows, 667 aliases),
  [`RuleConfig.cpp`](../RuleConfig.cpp) `loadChannelMappings()`.
- **Measured state:** LIVE rows whose alias has **no dispatch sink** —
  EVOM1 **219/291**, PMR **226/286**, AMS2 **168/238**, R3E **4/58**
  (`Tyre_Temp_Avg_FL/FR/RL/RR`). Dispatch tables expose only **96 keys**.
  Most unmapped rows are deliberately catalog-only (setup params, session metadata), but the
  schema has **no flag** distinguishing "intentionally not fed" from "sink missing", so
  `validate()` dumps several hundred names into `MemoSummary` on every AMS2/EVO/PMR connect.
- **Fix, in order:**
  1. Add an optional boolean to the mapping schema, e.g. `"feed": false` (or
     `"catalog": true`), parsed in `RuleConfig.cpp::loadChannelMappings()` into
     `ChannelMapping`. Default = feedable, so existing files keep working.
  2. In `build()`, skip `missingAliases` for rows flagged non-feedable.
  3. In `validate()`, additionally restrict warnings to aliases that exist in `AnalysisAlias`
     (i.e. ones a rule can actually consume), and **cap** the list (e.g. first 20 +
     `"... and N more"`).
  4. Annotate the mapping rows: mark catalog-only rows `feed:false`; leave genuinely missing
     sinks unflagged. The 4 R3E `Tyre_Temp_Avg_*` rows are a genuine gap — add sinks in
     `LiveChannelResolver.cpp` (the tyre-temp sinks are around lines **150-180**).
  5. Resolve the **160 rows carrying `VERIFY` in `sourceUnit`** (`"kW?"`, `"%?"`,
     `"VERIFY units on first capture"`) against real captures, or downgrade them to a
     tracked list so they stop masquerading as verified metadata.
     **Done — resolved as a documented inventory, mapping rows deliberately left
     unchanged.** 160 rows in `sourceUnit` plus 1 in `unit` only
     (`Steering_Wheel_Angle_Rad`), all in the `PMR` profile; 157 already `feed:false`,
     and the 4 feedable ones are `Tyre_Air_Temp_FL/FR/RL/RR` (unit uncertainty, not a
     missing channel — fixable by `factor`/`offset` once a real capture confirms it).
     No virtual channel can substitute: `parseVirtualAlias()` accepts only
     `difference_of_averages`, and `Rake` is the only virtual row. `sourceUnit` is
     parsed and stored but read nowhere, so it is documentation and cannot mislead the
     runtime. Recorded in [`DATA_MAPPING_SPEC.md`](./DATA_MAPPING_SPEC.md) §4.7.
- **Test (new harness, this is the important one):** add `mapping_dispatch_parity` to
  `scripts/run_tests.ps1` (harness table lines **44-83**). It loads `mapping.json` via
  `RuleConfig::loadChannelMappings()`, builds `ResolvedChannelTable::build(profile)` for each
  profile, and asserts **every feedable alias has a sink**. This is the guard that prevents
  the drift from recurring.
- **Verify:** `powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1 -Only mapping_dispatch_parity`

### P1-6 — Tablet HTTP server: `INADDR_ANY`, no authentication

- **File:** [`HttpServer.cpp`](../HttpServer.cpp) — `bind` at line **289**, `acceptLoop`
  **219-248**, routes `/` and `/api/report` at **195-204**.
- **Scope note:** routes are exact-match (no traversal) and output is escaped
  (`reportjson::jsonEscape` on `carName`/`trackName`/section content;
  [`TabletReportPage.h`](../TabletReportPage.h) uses `textContent` for bodies and `esc()` for
  the two dynamic banner strings). **The finding is exposure/auth, not injection.**
- **Fix:** add an INI setting for the bind address defaulting to `127.0.0.1`, with an
  explicit opt-in for LAN exposure. *(Implemented.)*
- **Token: implemented, then removed by product decision.** A persistent 32-hex token was
  shipped, but the viewer is read-only, is only ever used on a trusted home LAN, and a tablet
  cannot copy-paste a long token URL. The token was therefore deleted from the server, the
  publisher, the UI and the page; the **bind address is now the only gate**, and the settings
  dialog plus the status bar state in red that anyone on the network can read the reports.
- **Test:** `scripts/test_tablet_server.cpp` asserts `200` with no credentials, that a stray
  `token` query parameter is ignored, and that a non-loopback bind is refused unless the
  opt-in is set.

### P1-7 — `canCategorizeSetting()` is true only for `EvoM1`

- **File:** [`LapReportGenerator.cpp`](../LapReportGenerator.cpp) line **717**
- **Impact:** AMS2/PMR/R3E users can never receive a categorical setup recommendation — only
  "run comparative A/B test".
- **Fix:** either extend the predicate per profile once the required setup channels are known
  to be mapped for that profile, or keep the restriction and surface it explicitly in the
  report text ("categorical setup advice is only available for AC EVO"). Do not leave it as
  an unexplained silent downgrade.

### P1-8 — Lap splitting depends solely on the companion `.ldx`

- **File:** [`analyze_motec_setup.cpp`](../analyze_motec_setup.cpp) — `CH_LAP_BEACON` decoded
  into a local `beacon` at line **549** region that is never read (only `previousBeacon`,
  itself dead, is assigned); boundaries come only from `ReadBeaconMarkers()`.
- **Impact:** no `.ldx` → the whole file becomes one lap.
- **Fix:** use the decoded `beacon` channel as a fallback boundary source when
  `ReadBeaconMarkers()` returns no markers. Delete `previousBeacon` if it stays unused.

### P1-9 — `ReadBeaconMarkers()` naive XML scan

- **File:** [`MotecToCSV.cpp`](../MotecToCSV.cpp) line **40** region
- **As-is:** `xml.find("Time=\"")` over the whole document matches **any** `Time=` attribute
  and assumes microseconds.
- **Fix:** anchor the scan to the beacon element (e.g. search for the `Beacon`/`Marker` tag
  and read `Time=` only within that tag's extent), and validate the unit by digit count or by
  reading an explicit unit attribute if present. Reject implausible gaps (< 1 s, > 1 h) rather
  than emitting bogus lap boundaries.

### P1-10 — Throwing `StrToFloat` in the settings dialog

- **File:** [`MotecSettingsForm.cpp`](../MotecSettingsForm.cpp) — `EditPressLow`,
  `EditPressHigh`, `EditRearOuterVsFrontStiffC`
- **Fix:** switch these to `StrToFloatDef(<text>, <current g_thresholds value>)` to match the
  sibling fields, so a bad keystroke keeps the previous value instead of raising.

### P1-11 — 18 `[CornerSegmentation]` thresholds have no UI

- **Files:** [`MotecSetupForm.cpp`](../MotecSetupForm.cpp) save lines **728-753**, load lines
  **931-940**; [`MotecSettingsForm.cpp`](../MotecSettingsForm.cpp) (6 tabs: General, Tyre,
  Handling, Thermal, Suspension, Brake)
- **Fix:** add the fields to the Suspension tab (or a new Corner tab) following the existing
  read/write pattern. Use `StrToFloatDef` per P1-10.

### P1-12 — Ride-height fallback makes `RideHeightFL != RideHeightFR` impossible

- **File:** [`MotecSetupAnalyzer.h`](../MotecSetupAnalyzer.h) lines **2106-2119**
- **As-is:** the flag `hasRearWheelHeights` gates assignment of **all four** corners; the
  `hasAxleHeights` fallback duplicates `aeroHeight0`→FL+FR and `aeroHeight1`→RL+RR. The
  `Rake` virtual channel (`difference_of_averages`, positiveInputs FL/FR, negativeInputs
  RL/RR — the only `channelMappings` row without `profile`/`source`) then consumes values that
  are structurally symmetric, so axle-only profiles can never produce a meaningful rake
  difference. A profile supplying FL/FR/RL but not RR falls through to axle duplication.
- **Fix:** make the per-corner fallback independent — assign each corner from its own
  channel if present, else from its axle average, else leave unset. Do not change the
  `Rake` operation itself.

### P1-13 — `dispatchForChannel(key, profile)` ignores `profile`

- **File:** [`analyze_motec_setup.cpp`](../analyze_motec_setup.cpp) line **215** region
- **Fix:** either use the argument (per-profile dispatch where names collide across sims) or
  drop it from the signature and all call sites. Do not leave a parameter that advertises
  behaviour it does not provide.

---

## Iteration P2 — hygiene, documentation, dead code

**Exit criteria:** `git status` clean of build artifacts, `agents.md` matches the code, no
unreachable branches, no orphan binaries, no encoding hazards.

### P2-1 — Untrack build outputs and fix `.gitignore`

```powershell
git rm -r --cached Win64
```
Then extend [`.gitignore`](../.gitignore) with:
```
Win64/
Win64x/
scripts/*.log
scripts/*.log.err
.release_token.txt
```
Already correctly ignored (do not re-add): `Win32/`, `__history/`, `__recovery/`, `*.obj`,
`*.tds`, `*.local`, `*.identcache`, `scripts/*.exe`, `scripts/*.o`, `build_log.txt`, `data/`,
`.venv/`, `__pycache__/`.

> `.release_token.txt` currently exists on disk, is untracked, and is excluded **only** via
> `.git/info/exclude` (local, not shared) — a fresh clone would not ignore it. Moving the rule
> into `.gitignore` is the fix. Verify the file contains no live credential before committing;
> if it does, rotate it.

### P2-2 — Delete orphan test binaries

`scripts/` contains binaries with **no matching `.cpp` and no harness entry**:
`test_baseline_analyzer`, `test_column_units`, `test_handling_events`, `test_knowledge_package`,
`test_lapstats_parity`, `test_model_trainer`, `test_session_store`, `test_sqlite_spike`,
`test_track_segmentation`, `test_xgb_spike`. Confirm each is genuinely orphaned
(`git ls-files scripts`) then `git rm` them.

**Done.** All ten were untracked (`git ls-files scripts/test_*.exe` was empty — P2-1's
`scripts/*.exe` rule already covered them) and had no `.cpp`, so they were deleted from disk
rather than `git rm`'d. Re-check: no `scripts/test_*.exe` without a matching `.cpp` remains.

### P2-3 — Commit or restore the three deleted docs

`docs/IMPLEMENTATION_PLAN_DIAGNOSTIC_ENGINE.md`,
`docs/instructions_agent_IA_suspension_ACEVO.md`,
`docs/specification_agent_diagnostic_multisignal_setup.md` are deleted but uncommitted.
Decide explicitly; if deleted because they are superseded, say so in the commit message and
point to the replacement.

**Done — restored, not deleted.** All three are tracked and present. They are the design notes
behind the `diag::` layer and the ACEVO suspension agent spec, still referenced by live code
comments; deleting uncommitted work that had never been reviewed was not justified.
`agents.md` §12 now links the first.

### P2-4 — Rewrite `agents.md`

[`agents.md`](../agents.md) declares itself "the source of truth for architecture and
diagnostics" and is materially stale. Correct:
- **§3 says 5 rules, §5 says 4, code registers 5** (`buildDefaultAnalysisRegistry`,
  `MotecSetupAnalyzer.h:2050`).
- **Add the entire `diag::` engine**: 8 detectors in `buildDefaultDiagnosticRegistry`
  ([`DiagnosticEngine.h:715`](../DiagnosticEngine.h)), rendered into
  `ReportSection::Diagnostics` by `buildDiagnosticsSection`
  ([`LapReportGenerator.cpp:884`](../LapReportGenerator.cpp)).
- **Correct the false claim** "Tyre-temp L/R swap stays in C++ (non-linear, by design)" — it
  now lives in `mapping.json` rows.
- **Document the Stage-2 corner pipeline** and note that `MotecSetupAnalyzer.h` includes
  **both** `CornerAnalysis.h` and `CornerSegmenter.h` immediately before `LapStats`
  (lines **1626-1627**); the current text only constrains `CornerAnalysis.h`.
- **Add the missing modules to the source map:** `DiagnosticEngine.h`, `CornerIdentity.h`,
  `CornerAnalysis.h`, `CornerSegmenter.h`, `HttpServer.*`, `TabletPublisher.*`,
  `TabletReportPage.h`, `ReportJsonWriter.h`, `LdEncoder.*`, `ReleaseInfo.*`,
  `SessionRecorder.*`.
- **Document the tablet HTTP server** (routes, port, auth after P1-6) and the **self-update
  state machine** (`m_updateState` 0 idle / 1 download / 2 restart / 3 error; swap strategy
  rename→`.old.exe` with 5 retries on `ERROR_ACCESS_DENIED`, then `CreateProcessW` of
  `MotecDataAnalyser.new.exe /updated "<origName>"`; `wasJustUpdated()` guards an update loop;
  8-slot declined-tag ring in the INI).
- **Document the live threading model:** `captureThreadFunc()` polls shared memory off the UI
  thread for EVO (1 ms), AMS2 (8 ms), R3E (1 ms) into `frameBuffer` (capped at 1000 via
  `erase(begin())`); `LiveTimerTimer` swaps and processes on the UI thread; PMR stays on the
  timer (non-blocking UDP); the adaptive `LiveTimer->Interval` (clamped 2-33 ms, updated every
  15 frames) controls the **UI drain rate only**, not the capture rate.
- **Document the ride-height sink mapping:** `Ride_Height_FL→aeroHeight0`, `FR→aeroHeight1`,
  `RL→aeroHeight2`, `RR→aeroHeight3`.

### P2-5 — Remove dead code and duplicated logic

- [`MotecSetupAnalyzer.h:583-597`](../MotecSetupAnalyzer.h) `mapAnalysisResultToReportSection`
  uppercases but never strips spaces; emitted categories are only `"Engine"`, `"Brake"`,
  `"Tyres"`, `"Handling"`, so the `ENGINECOOLING`/`COOLING`/`TYRE`/`DAMPER`/`TRACTION`/
  `STEERING` branches are dead. Either normalise spaces and keep them, or delete them.
- [`LapReportGenerator.cpp:884`](../LapReportGenerator.cpp) `buildDiagnosticsSection()`
  computes `anyCategoricalRec` then `(void)anyCategoricalRec;`, while
  `anyFindingHasCategoricalRec()` at line **977** re-implements the identical gate A/B/C
  logic. Delete the voided local and call the shared helper.
- `CauseEntry` / `Recommendation` in `MotecSetupAnalyzer.h` are leftovers of the removed
  recommendation pipeline. Keep only if the report engine will re-wire them soon; otherwise
  delete and note the removal.
- `beacon` / `previousBeacon` in `parseMotecLd` — resolve via P1-8, then delete what remains
  unused.
- `CH_STEERANGLE` — resolved by P0-2 (becomes live, not dead).

### P2-6 — Presentation and localisation

- **Encoding:** [`DiagnosticEngine.h`](../DiagnosticEngine.h) emits `°/s`, `°C` and accented
  French in **narrow** literals, while [`LapReportGenerator.cpp:737`](../LapReportGenerator.cpp)
  deliberately uses ASCII (`"deg C"`) with an explicit comment that bcc32c encodes narrow
  literals as CP1252 and the memo/JSON paths are ANSI. Normalise the diagnostic engine to the
  same policy (ASCII, or widen to `wchar_t` consistently) so the tablet/JSON path cannot
  mojibake.
- `humanizeCauseId()` ([`LapReportGenerator.cpp:723`](../LapReportGenerator.cpp)) is
  English-only → FR reports show English cause names. Add FR labels.
- Hardcoded English strings sit next to `isFr` ternaries in `MotecSetupForm.cpp`
  ("Auto: new session started.", "Live capture stopped. No laps captured.",
  "Live: connection lost (AMS2 process not found)."). Route them through the same `isFr`
  pattern.
- Pre-existing mojibake in `MotecSetupForm.cpp` (`plan Â§6`, `Connect\u00e9 Â· sim`,
  `"Connected \xc2\xb7 read "`) — UTF-8 bytes rendered as CP1252. Repair the literals.
- Missing channels are rendered to end users as `alias#<enum ordinal>` in the diagnostics
  block. Add a human-readable alias-name table.

### P2-7 — Close the test-coverage gaps

Current harnesses (19, [`scripts/run_tests.ps1`](../scripts/run_tests.ps1) table)
cover the PMR decoder/feed/socket, report JSON, tablet server, comparison engine, corner
analysis, LD bounds, LDX markers, lap boundaries, front-understeer units, section mapping,
ride-height fallback, mapping/sink parity, JSON encoding, report labels, diagnostic engine,
release info and real-file corner analysis. `comparison_engine` is genuinely good — it pins
confidence-label thresholds and gate-A behaviour
(`test_comparison_engine.cpp:385-397, 867-868`).

**Untested — add harnesses in this order:**
1. `diagnostic_engine` — the 8 `diag::` detectors (this is exactly where two dead/broken
   detectors live). Reuse the `comparison_engine` argument set. **Done.**
2. `mapping_dispatch_parity` — created in P1-5; the highest-value guard in this plan.
   **Done, shipped as `mapping_sink_parity`.**
3. `section_mapping` — `mapAnalysisResultToReportSection` + `buildDiagnosticsSection` output.
   **Done.**
4. `ld_bounds` — truncated-buffer fuzz for `DecodeMotecLd` (P0-3). **Done.**
5. `self_update` — `ReleaseInfo` parsing + digest verification (P0-7). Network calls behind an
   injectable transport so the harness stays offline. **Done, shipped as `release_info`**
   (64 checks; the name avoids `update`, which the linker treats as an elevation request —
   see the comment in `run_tests.ps1`). It found two real `ReleaseInfo.cpp` bugs:
   `versionSegments()` double-pushed its last segment, which ranked a pre-release above the
   final release of the same number and made the self-update prompt answer "You are up to
   date" wrongly; `normalizeLineEndings()` collapsed CRLF into a lone CR, which VCL `TMemo`
   does not split on. Digest verification itself was already covered by `comparison_engine`.

`MotecSetupForm` (all live-capture threading, self-update UI) is a VCL god class — 114
top-level functions. Do **not** attempt to unit-test it as-is. Extract the pure logic
(frame drain, adaptive interval, latch decisions) into a header the harnesses can compile.

---

## Suggested commit sequence

| # | Task | Iteration | Risk |
|---|------|-----------|------|
| 1 | commit/stash the dirty tree | — | low |
| 2 | P0-1 `RearOversteerRule` + test | P0 | low |
| 3 | P0-2 `CH_STEERANGLE` dispatch + test | P0 | low |
| 4 | P0-3 `DecodeMotecLd` bounds + test | P0 | low |
| 5 | P0-4 PMR bind-address off-by-one | P0 | low |
| 6 | P0-5 double `generateLiveReport` | P0 | low |
| 7 | P0-6 data races / join handshake | P0 | medium |
| 8 | P0-7 self-update lifetime + digest | P0 | medium |
| 9 | P1-1 `latG / 9.81` display | P1 | low |
| 10 | P1-2 `lsdHigh()` + wire-or-delete decision | P1 | low |
| 11 | P1-3 magic numbers → `Thresholds` + INI + UI | P1 | medium |
| 12 | P1-4 `ProfileName()` R3E | P1 | low |
| 13 | P1-5 mapping `feed` flag + parity harness | P1 | medium |
| 14 | P1-6 tablet bind + token | P1 | medium |
| 15 | P1-7 `canCategorizeSetting` | P1 | low |
| 16 | P1-8 / P1-9 beacon handling | P1 | medium |
| 17 | P1-10 / P1-11 settings dialog | P1 | low |
| 18 | P1-12 ride-height fallback | P1 | medium |
| 19 | P1-13 `dispatchForChannel` profile arg | P1 | low |
| 20 | P2-1 / P2-2 / P2-3 repo hygiene | P2 | low |
| 21 | P2-4 `agents.md` rewrite | P2 | low |
| 22 | P2-5 dead code removal | P2 | low |
| 23 | P2-6 encoding + localisation | P2 | medium |
| 24 | P2-7 remaining harnesses | P2 | low |

**Stop conditions.** If a P0 fix changes report output for a known-good sample file, stop and
re-examine: the corner-segmentation byte-identity rule and the "no silent gap" vehicle-DB
policy are the two invariants this codebase protects deliberately. If P1-5's parity harness
cannot pass without inventing sinks for catalog-only rows, that is confirmation the `feed`
flag is required — do not add sinks just to silence it.
