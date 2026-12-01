# Agent Instructions: Motec Data Analyser

> **Toolchain, build & debug:** see [`.ai/skills/AGENTS.md`](./.ai/skills/AGENTS.md).
> This file is the **source of truth for architecture and diagnostics**.

## 1. Data Flow (end-to-end)

```
Source file (CSV / LD-LDX) / Live capture (AMS2, AC EVO, PMR UDP, RaceRoom)
        |
        v
+------------------------------------------------------+
| PARSE                                                |
|  parseMotecLd() -> DecodeMotecLd() (MotecToCSV.cpp)  |
|  Live: Ams2LiveCapture / AcsEvoLiveCapture           |
|        PmrLiveCapture (UDP, no file import)          |
|        RaceRoomLiveCapture (shared memory, r3e.h)    |
|    each feed = raw dict + table-driven sink:         |
|      build std::unordered_map<string,double> of     |
|      RAW values -> LiveChannel::FeedLapFromTable()   |
|      applies mapping.json LIVE rows                 |
|      (v = raw*factor+offset) into LapStats          |
|  Output: std::vector<LapStats>                       |
+------------------------------------------------------+
        |
        v
+------------------------------------------------------+
| SELECT + AVERAGE                                     |
|  LapReportGenerator::selectValidLaps()               |
|  LapReportGenerator::averageSelectedLaps()           |
|  Output: averaged LapStats                           |
+------------------------------------------------------+
        |
        v
+------------------------------------------------------+
| ALIAS RESOLUTION                                     |
|  buildDataProviderFromLap(lap)                       |
|    -> DataProvider (alias gateway + virtual channels)|
+------------------------------------------------------+
        |
        +------------------+---------------------------+
        |                  |                           |
        v                  v                           v
+----------------+  +-----------------+  +--------------------------+
| RULES (5)      |  | DIAG ENGINE (8) |  | STAGE 2a CORNERS         |
| AnalysisRegistry| | diag::          |  | CornerSegmenter feeds    |
| .evaluateAll() |  | Diagnostic-     |  | lap.corners;             |
| (section 3)    |  | Registry        |  | buildCornerEvidence()    |
|                |  | (section 4)     |  | (section 5)              |
+----------------+  +-----------------+  +--------------------------+
        |                  |                           |
        +------------------+---------------------------+
                           v
+------------------------------------------------------+
| REPORT GENERATION                                    |
|  mapAnalysisResultToReportSection()                  |
|  LapReportGenerator::generate*()                     |
|  buildDiagnosticsSection() / buildCornerTable()      |
|  Output: ReportResult (map<ReportSection, SectionData>)|
+------------------------------------------------------+
        |
        v
+------------------------------------------------------+
| UI (MotecSetupForm)                                  |
|  UpdateReportTabs / UpdateTireTemps /                |
|  UpdateBrakeTemps / UpdateSuspension                 |
|  (GDI+ PaintBox rendering, no TChart)               |
|  Side outputs: TabletPublisher -> HttpServer (:8765) |
|                ReportJsonWriter, LdEncoder           |
+------------------------------------------------------+
```

## 2. Configuration Layer

### Files (all exe-relative)

| File | Purpose | Loaded by |
|------|---------|-----------|
| `MotecDataAnalyser.ini` | UI options: `[General]` ReportLanguage / ChannelProfile / LiveCapture / PreReleaseUpdates / GenerateMoTecFile / EnableMomLog, per-dialog `LastFolder`; `[Window]` geometry; `[PMR]` Port; `[WebServer]` tablet viewer port / bind / LAN opt-in; `[ReleaseInfo]` update cache + declined tags | on start / on change |
| `MotecDataAnalyser.thresholds.ini` | Numeric thresholds (`g_thresholds`), `[SymptomWeights]` overrides, `[Diagnostic]` detector constants, `[CornerSegmentation]` block; auto-created if missing | at startup -> **restart required** after edits |
| `MotecDataAnalyser.rules.json` *(optional)* | Custom symptoms / aliases / weights (JSON). Fallback: `buildDefaults()` in code | at startup, before thresholds |
| `MotecDataAnalyser.mapping.json` | Channel alias mappings per profile (EVOM1, AMS2, PMR, R3E) + virtual channels (Rake) | at startup, after rules |

### Load order (constructor of `TFormMotecSetup`)

```
1. loadRuleConfig()            -> rules.json  (fallback: buildDefaults())
2. loadChannelMappingConfig()  -> mapping.json (fallback: empty mappings)
3. loadThresholds()            -> thresholds.ini + [SymptomWeights] (overrides JSON weights)
```

Priority for cause weights: **INI `[SymptomWeights]` > rules.json > `buildDefaults()`**.

### RuleConfig (`RuleConfig.h/.cpp`) — singleton

- `instance()`, `load(path) -> RuleLoadStatus{Ok, FileNotFound, ParseError}`, `resetToDefaults()`
- `findRule(symptom)`, `rules()` / `rulesRef()`
- `resolveAlias(profile, key, outKey)` — generic alias table first, then the profile-specific
  table (which today exists for `ChannelProfile::EvoM1` only)
- `loadChannelMappings(path)` — parses `mapping.json` into `channelMappings()`
- `buildDefaults()` — built-in symptom catalog with causes + weights

### DataProvider (`MotecSetupAnalyzer.h`)

- Alias gateway: `getValue(AnalysisAlias)` -> direct value or virtual-channel resolution (recursive, max depth 16)
- Virtual channels: `Rake` = difference of front/rear ride-height averages. `parseVirtualAlias()`
  accepts **only** the `difference_of_averages` operation; `Rake` is the only virtual row in the
  shipped `mapping.json`.
- `setChannelMappings()` — injects the mapping table from RuleConfig
- `buildDataProviderFromLap(lap)` fills: water/oil temps, steer/yaw averages, wheel slip (LF->front, LR->rear), 4 pressures, 12 tyre temps, ride heights

## 3. Active Analysis Rules (5)

Defined inline in `MotecSetupAnalyzer.h`, registered by `buildDefaultAnalysisRegistry()`:

| Rule | Category | Logic |
|------|----------|-------|
| `EngineTemperatureRule` | Engine/Cooling | Water/oil temp vs `waterTempMax`/`oilTempMax` -> Critical |
| `BrakeTemperatureRule` | Brake | Per-wheel disc temp vs VehicleDb fade-high/fade-low windows -> Critical / Warning |
| `TyreTemperatureRule` | Tyre | Inner<=Outer -> camber; Middle vs shoulders -> pressure |
| `TyreSuspensionBalanceRule` | Tyres | Rear outer vs front outer temp diff → rear suspension too stiff (> threshold) or too soft (< 0 °C) |
| `HandlingBalanceRule` | Handling | Wheel slip vs max; steer/yaw combos -> under/oversteer |

Each rule implements `AnalysisRule`:
- `requiredInputs()` -> list of `AnalysisAlias`
- `evaluate(provider, settings)` -> `AnalysisResult{severity, category, title, description, recommendation}` (or empty if insufficient data)

The **only** active evaluation path:

```cpp
// analyze_motec_setup.cpp
evaluateLapWithRules(lap, settings) {
    DataProvider provider = buildDataProviderFromLap(lap);
    provider.setChannelMappings(RuleConfig::instance().channelMappings());
    const AnalysisRegistry registry = buildDefaultAnalysisRegistry();
    return registry.evaluateAll(provider, settings);
}
```

## 4. Diagnostic Engine (`diag::`, `DiagnosticEngine.h`)

A **second, independent** rule layer. It does not produce `AnalysisResult`; it produces
`DiagnosticFinding` (symptom id + confidence + `rankedCauses` from `diag::rankCauses()` against
the `RuleConfig` symptom catalog). Header-only, `namespace diag`.

Registered by `diag::buildDefaultDiagnosticRegistry()` — **8 detectors**:

| Detector | Symptom family |
|----------|----------------|
| `RearTractionLossOnExitRule` | traction on corner exit |
| `FrontUndersteerRule` | front understeer (lateral-G evidence in **g**, not m/s² — P1-1) |
| `RearOversteerRule` | rear oversteer (needs `LatGAvg` — P0-1) |
| `BrakeLockupInstabilityRule` | lockup / braking instability |
| `BumpstopEngagementRule` | suspension hitting the bumpstops |
| `DamperAsymmetryRule` | bump/rebound asymmetry |
| `DamperHighSpeedShareRule` | excessive high-speed damper share |
| `ThermalDegradationRule` | **Phase 4 stub — registered but always returns empty** |

Wiring (this is the only call site):

```cpp
// LapReportGenerator.cpp, Phase 3 block of generate()
DataProvider diagProvider = buildDataProviderFromLap(lap);
diagProvider.setChannelMappings(RuleConfig::instance().channelMappings());
const std::vector<DiagnosticFinding> diagFindings =
    diag::buildDefaultDiagnosticRegistry().evaluateAll(diagProvider, settings);
```

Rendering: `buildDiagnosticsSection()` (`LapReportGenerator.cpp`) writes
`ReportSection::Diagnostics`; `diagnosticsSectionIsActionable()` sets `hasRecommendation`.
Catalog ids are machine-readable; human-facing wording comes from `ReportLabels.h`.
The Diagnostics tab is shown for **all** profiles, but the categorical setup advice stays
EvoM1-only (`canCategorizeSetting()`, P1-7).

Detector constants live in `Thresholds` / `[Diagnostic]` in `thresholds.ini` — do not add new
magic numbers in this header (P1-3).

## 5. Stage 2a — Track-Corner Pipeline

`MotecSetupAnalyzer.h` includes **both** `CornerAnalysis.h` and `CornerSegmenter.h` immediately
before `LapStats` (around lines **1774-1775**), and `CornerIdentity.h` near the top of the file
(line **28**) because `DiagnosticFinding` needs `CornerKey` without a dependency cycle.

- `CornerIdentity.h` — `CornerKey` / `CornerTier` / `CornerClass` + track-id helpers, no deps.
- `CornerSegmenter.h` — turns one lap's sample stream into per-corner evidence
  (`addSample(CornerSample)`, `setTrackIdentity()`, `reset()`). Gated by the
  `[CornerSegmentation]` block in `thresholds.ini` (20 numeric thresholds plus `Enabled`,
  editable in the **Corners** settings tab, P1-11). Disabled by default.
- `CornerAnalysis.h` — the track-corner data model + `buildCornerEvidence(lap.corners, ...)`,
  rendered by `buildCornerTable()` into the **same** `ReportSection::Diagnostics`.
  Guarded by `lap.cornersAvailable()`.

Authoritative spec:
[`docs/Motec_data_analyser_reflexion/Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md`](./docs/Motec_data_analyser_reflexion/Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md).

> **Naming:** "corner" in this codebase means **wheel station** (LF/RF/LR/RR) for damper/slip/
> travel types (`DamperWheelStats`, `evaluateDamperWheel`, `pickDamperHistogram`). Track-corner
> types are the Stage 2 types above (`CornerKey`, `CornerEvidence`, `CornerTier`). Do not reuse
> the wheel-sense name for track corners.

## 6. Damper-Velocity Detection (in `MotecSetupAnalyzer.h`)

Inline in the core analyzer header (previously `RecommendationEngine.h/.cpp`, now merged):

- `detail::evaluateDamperWheel(stats, wheelLabel, ...)` -> detects 3 issues:
  1. Bump/rebound asymmetry > threshold
  2. High-speed share > max
  3. Low-speed share high AND stdDev < max (suspension nearly static)
- `hasDamperIssue(stats)` = shorthand for one wheel-station histogram

> **Note:** The structured `Recommendation` pipeline (`computeConfidence`, `dataQualityLabel`,
> `applyRuleToRecommendation`, `findSymptomRule`) was **removed** as dead code, and the orphan
> `Recommendation` struct with it (`DiagnosticFinding` carries that data now). `CauseEntry` is
> **live**: it is the currency of the `RuleConfig` symptom catalog and `diag::rankCauses()`.

## 7. Live Capture Threading Model

`captureThreadFunc()` (started only for EVO / AMS2 / R3E) polls shared memory **off** the UI
thread and queues frames under `frameMutex`:

| Profile | Poll cadence | Note |
|---------|--------------|------|
| AC EVO | 1 ms | sim writes the physics page at ~333 Hz (~every 3 ms); 1 ms never misses a frame |
| AMS2 | 8 ms | chosen to exceed the sim's `mSequenceNumber` write rate |
| RaceRoom (R3E) | 1 ms | sim writes ~400 Hz; torn reads rejected by the tick double-check in `R3eReadFrame` |
| (not connected) | 10 ms | idle backoff |
| **PMR** | — | **no capture thread**: UDP drain is already non-blocking, handled on the timer |

`frameBuffer` is a deque capped at **1000** frames; `pop_front()` drops the oldest in O(1).
Overflow and queued frames discarded on stop/reconnect are counted and summarized in the UI.
`stopLiveCapture()` joins the worker before changing connection state or closing shared memory.
`LiveTimerTimer` (UI thread) `swap`s the buffer out and processes it. The live summary
distinguishes capture-thread accepted-frame rate from UI-processed rate and shows queue depth
and overflow drops, so a slow producer can be separated from a lagging consumer.

The **adaptive** `LiveTimer->Interval` is clamped to **2-33 ms** and written at most every
**15 accepted frames** (~4 Hz at 60 fps), together with the live-FPS readout on
`LabelLiveStatus`. It controls the **UI drain rate only** — never the capture rate above.

## 8. Tablet HTTP Server and Self-Update

### Tablet report server (`HttpServer.*`, `TabletPublisher.*`, `TabletReportPage.h`)

- Default port **8765** (`TabletPublisher(int defaultPort = 8765)`); `setPort()` applies on the
  next start while stopped.
- Bound to **loopback by default**. There is **no authentication**: the viewer is read-only and
  the threat model is a trusted home LAN, so the **bind address is the only gate**. LAN exposure
  is an explicit opt-in (`[WebServer] AllowRemote` + `BindAddress=0.0.0.0`, checkbox *Allow LAN
  access*), and the server refuses a non-loopback bind unless that opt-in is set. Once ticked,
  anyone on the network can read the reports — the settings dialog and the status bar both say
  so in red.
- Routes: `GET /` and `GET /index.html` -> the self-contained HTML page (`TabletReportPage.h`,
  no CDN); `GET /api/report` -> the stored JSON payload from `ReportJsonWriter.h`
  (always 200; initial state is an empty document).
- The address shown to the user comes from the single shared `GetLocalLanIp()` (defined in
  `MotecSetupForm.cpp`, declared `extern` in `MotecSettingsForm.cpp`): it walks every
  `h_addr_list` entry, skips `127.x` / `169.254.x`, prefers a private-range address and falls
  back to `localhost`. Both the settings dialog and the main-window status bar call it, so they
  can never disagree again.
- `TabletPublisher` owns the server lifecycle and was extracted from `MotecSetupForm.cpp` so it
  is unit-testable without VCL (harness `tablet_server`).

### Self-update state machine (`ReleaseInfo.*` + `MotecSetupForm`)

- Progress is `SelfUpdateState` (in `MotecSetupForm.h`): `state` **0 idle / 1 downloading /
  2 restarting / 3 failed**, plus `received` / `total` and `failIntegrity` (set when state 3
  came from a missing digest or a SHA-256 mismatch, so the UI can word it correctly).
- Download goes to `MotecDataAnalyser.new.exe`; the running exe is **not** overwritten.
  Swap strategy: move the current exe to `MotecDataAnalyser.old.exe` (retry up to 5 attempts,
  sleeping 1 s on `ERROR_ACCESS_DENIED`), then `CreateProcessW` of
  `MotecDataAnalyser.new.exe /updated "<origName>"`. The new instance's `WinMain` renames
  `.new.exe` to the canonical name and deletes `.old.exe`.
- `wasJustUpdated()` suppresses the update prompt for that instance — its compiled
  `kAppVersion` is still the old one, so without the guard it would update in a loop against
  its own `.new.exe`.
- Declined tags: **8-slot** ring `m_declinedUpdateTags[8]`, persisted as
  `[ReleaseInfo] Declined0..7`.
- The downloaded exe is verified against the SHA-256 published in the release body
  (`extractSha256FromReleaseBody` / `fileMatchesSha256`, P0-7).
- `compareVersions()` is numeric segment-by-segment (`5.10 > 5.9`); a `-pre` / `-rc` / `-beta`
  tag ranks **below** the final release of the same number. `versionSegments()` stops at the
  first non-digit/non-dot after a digit — the suffix digits must never become segments.
- The feed reads **only** releases of the public `jducable00-gif/MotecDataAnalyser-Releases`
  repo; see [`docs/RELEASE_PROCEDURE.md`](./docs/RELEASE_PROCEDURE.md).

## 9. Source Map

| File | Role |
|------|------|
| `Project1.cpp` | `WinMain`, creates `TFormMotecSetup`; handles the `/updated` swap cleanup |
| `MotecSetupForm.h/.cpp/.dfm` | Main VCL form: file dialogs, progress, report tabs, GDI+ paint boxes (tyre temps, suspension/damper), threshold INI load/save, live-capture wiring + threading, opt-in exe-relative `mom.log` diagnostics, self-update UI |
| `MotecSettingsForm.h/.cpp/.dfm` | Threshold editor dialog (9 tabs: General, Tyre, Handling, Thermal, Suspension, PMR UDP, Tablet Viewer, Diagnostics, Corners). Reads/writes `g_thresholds` directly |
| `LiveChannelResolver.h/.cpp` | Table-driven live feed: `ResolvedChannelTable::build(profile)` resolves mapping.json LIVE rows into per-alias value sinks (`FeedLapFromTable(lap, rawDict, table, tSeconds)`); damper dual-write for PMR (springStrain → susTravel + damper addSample) attached at build time. Ride-height sinks: `Ride_Height_FL→aeroHeight0`, `FR→aeroHeight1`, `RL→aeroHeight2`, `RR→aeroHeight3` |
| `MotecSetupAnalyzer.h` | Core types: `LapStats`, `DataProvider`, `AnalysisAlias`, `ChannelMapping`, `AnalysisRule`, `AnalysisRegistry`, `AnalysisResult`, `AnalysisSettings`, `Thresholds` + `g_thresholds`, **5** inline rule classes, damper-velocity detection (`evaluateDamperWheel`, `hasDamperIssue`), `CauseEntry` (used by the `diag::` cause ranking). Includes `CornerIdentity.h` early and `CornerAnalysis.h` + `CornerSegmenter.h` just before `LapStats` |
| `DiagnosticEngine.h` | `namespace diag`: 8 symptom detectors, `DiagnosticRegistry`, `buildDefaultDiagnosticRegistry()`, `findSymptom()`, `rankCauses()` -> `DiagnosticFinding` |
| `ReportLabels.h` | Presentation labels for the machine-readable catalog ids (symptoms / causes / adjustments) so the report never humanises ids by string munging |
| `CornerIdentity.h` | Stage 2a: `CornerKey` / `CornerTier` / `CornerClass` + track-id helpers; dependency-free so `DiagnosticFinding` can use it |
| `CornerAnalysis.h` | Stage 2a: track-corner data model, `CornerEvidence` / `CornerEvidenceOptions`, `buildCornerEvidence()` |
| `CornerSegmenter.h` | Stage 2a: lap sample stream -> per-corner segments (`addSample`, `setTrackIdentity`), gated by `[CornerSegmentation]` |
| `analyze_motec_setup.cpp` | LD/LDX parsing (`parseMotecLd`), `buildDataProviderFromLap`, `evaluateLapWithRules`, `mapAnalysisResultToReportSection`, `saveSymptomWeights`/`loadSymptomWeights`. File-import path still uses flat alias maps (not migrated — no silent-gap risk, see plan §11 Q6) |
| `RuleConfig.h/.cpp` | Singleton: symptom registry + channel alias mappings + JSON parser. `buildDefaults()`, `resolveAlias()`, `loadChannelMappings()` |
| `VehicleDb.h/.cpp` (+ `VehicleDbRow.h`, `VehicleDbBuckets.h`, 4× `VehicleDbData_*.cpp`) | **Layer 1** embedded AMS2 vehicle DB (**506 cars** at runtime: 159 + 160 + 160 + 27 across the four letter buckets; the `// 160 cars` / `(507 cars)` comments the generator writes into `VehicleDbBuckets.h` and `VehicleDbData_A_F.cpp` are stale — the counts come from `sizeof`, so the API is right regardless). Plain C++ aggregate rows — one aligned line per car, split by letter range. Source JSON (`data/reference/ams2_vehicles_db.json`) is converted to `.cpp` tables by `scripts/json_to_vehicle_db.py`; no runtime file I/O or JSON parsing. Typed API: `Ams2VehicleDb::instance()` → `find(name, car)` / `vehicleCount()` / `allNames()`, exposing mass/CG + per-wheel brake temp ranges + engine temps |
| `LapReportGenerator.h/.cpp` | Lap selection/averaging, report section generation (`generate*`), `buildDiagnosticsSection()`, `buildCornerTable()`, `ReportResult` |
| `MotecToCSV.h/.cpp` | Binary LD/LDX decoder (`DecodeMotecLd`), Bresenham resampling, beacon markers, session metadata |
| `LdEncoder.h/.cpp` | Writes MoTeC-compatible binary `.ld` files + XML `.ldx` beacon companions; layout is the inverse of `DecodeMotecLd()` |
| `SessionRecorder.h/.cpp` | In-memory buffer of high-frequency live samples for LD export; active only while the "Generate MoTeC File" toggle is on |
| `ReportJsonWriter.h` | Header-only JSON dumper for the tablet payload. No VCL — pure `std::string` I/O so it is unit-testable standalone |
| `HttpServer.h/.cpp` | Minimal embedded Winsock GET-only server for the tablet viewer: loopback bind (LAN needs the opt-in), no auth, `/`, `/index.html`, `/api/report` |
| `TabletPublisher.h/.cpp` | Server lifecycle + payload publishing (live status frame, full averaged-lap report), extracted from `MotecSetupForm.cpp` for testability |
| `TabletReportPage.h` | Self-contained mobile-first HTML document served at `GET /` (no external CDN/framework) |
| `ReleaseInfo.h/.cpp` | GitHub release feed: `AppRelease`, `compareVersions`, `isUpdateAvailable`, `parseLatestReleaseJson`, `extractSha256FromReleaseBody`, `computeFileSha256` / `fileMatchesSha256`, `fetchLatestReleaseSync` / `fetchLatestReleasesAsync` / `takePendingRelease`, `markJustUpdated` / `wasJustUpdated`, `downloadReleaseAsset`, `ReleaseInfoLog`. `ReleaseInfo.h` `#pragma comment`s `winhttp` and `bcrypt` |
| `Ams2LiveCapture.h/.cpp` | AMS2 shared-memory: binary parse + data-quality guards only; raw dict → table feed (`FeedLapFromTable`). `<Sim>GetChannelTableWarning()` surfaces unresolved mapping rows at startup |
| `AcsEvoLiveCapture.h/.cpp` | AC EVO shared-memory: same raw-dict + table-feed pattern as AMS2; wheel-speed factor derived from `kWheelRadiusM`, TCS/ABS boolean→% pre-computed into the dict |
| `PmrLiveCapture.h/.cpp` | PMR UDP live capture (non-blocking socket, decodes RaceInfo/ParticipantState/VehicleTelemetry) -> raw dict → table feed. No file import; uses the `"PMR"` mapping.json profile (`ChannelProfile::Pmr`). Player id tracked from first `isPlayer==true` participant state (`PmrGetPlayerId()`) |
| `RaceRoomLiveCapture.h/.cpp` | RaceRoom (rFactor-style) shared-memory live capture: attaches the `r3e` shared-memory block, copies a frame with a torn-read guard (`game_simulation_ticks` read before/after the copy via a `volatile` pointer; mismatch -> retry next tick) -> raw dict → table feed. Uses the `"R3E"` mapping.json profile |
| `r3e.h` | RaceRoom shared-memory layout (`r3e_shared`, `r3e_int32` typedef, `player.game_simulation_ticks`) |
| `Ams2SharedMemory.h`, `AcsEvoSharedMemory.h` | Shared-memory layout structs |
| `Project1PCH1.h` | Precompiled header (`vcl.h`, `tchar.h`) |
| `MotecDataAnalyser.mapping.json` | Channel alias mappings (copied to build output by `Project1.cbproj`) |

## 10. Key Design Constraints

- **Simulator-agnostic**: rules use semantic aliases via `DataProvider`, never raw channel
  names. New simulators require only a new mapping profile in `mapping.json`.
- **Unit conversions live in `mapping.json`, not in C++** — including the AMS2 tyre-tread
  L/R swap, which is encoded by the `mTyreTempLeft/Center/Right[N]` rows (e.g.
  `Tyre_Temp_FL_Outer ← mTyreTempLeft[0]`, `Tyre_Temp_FR_Inner ← mTyreTempLeft[1]`). The
  capture code only publishes the raw per-wheel array; do not re-add a swap in C++.
- **Vehicle DB is AMS2-only** (`Ams2VehicleDb`): the embedded Layer 1 reference data covers
  Assetto Corsa Mod 2 vehicles exclusively. AC EVO / PMR / R3E have no equivalent table — code
  must guard with `has*` flags or skip vehicle-specific logic for those profiles.
- **Data-driven rules**: symptoms/aliases/weights come from `RuleConfig` (code defaults +
  optional JSON). No recompile to add a symptom. Detector constants come from `Thresholds` /
  `[Diagnostic]`; corner thresholds from `[CornerSegmentation]`.
- **`feed:false` mapping rows are catalog-only**: documented aliases with no sink. They must
  not be reported as missing sinks by `ResolvedChannelTable::build()`. See
  [`docs/DATA_MAPPING_SPEC.md`](./docs/DATA_MAPPING_SPEC.md) §4.7 for the `VERIFY` inventory.
- **Exe-relative paths**: all file I/O anchored to the executable directory (`AppDirPath()`), never absolute.
- **GDI+ rendering**: all charts are custom GDI+ in PaintBox. No TChart components.
- **`profile`** is accepted by `LapReportGenerator::generate()` and now used for the
  categorical-advice restriction (P1-7); the rest of the report content is profile-independent.
- **Source encoding is decided by the BOM** — there is no `/utf-8` flag in the build. Files
  with a BOM (`ReleaseInfo.h`, `ReportLabels.h`) may carry non-ASCII literals; files without
  one (`DiagnosticEngine.h`, `ReportJsonWriter.h`) must stay pure ASCII or the literals
  mojibake. Hex escapes are greedy: `"\xB0C"` is one escape — split with adjacent literals.

## 11. Operational Guidelines

### When implementing a NEW analysis rule:
1. **Verify Aliases**: Check `RuleConfig.cpp` / `mapping.json` to ensure all required channels are mapped as semantic aliases. If not, add them first.
2. **Create Rule Class**: Inherit from `AnalysisRule` in `MotecSetupAnalyzer.h`. Implement `requiredInputs()` and `evaluate()`.
3. **Register**: Add the rule to `buildDefaultAnalysisRegistry()`.
4. **Ensure Localization**: There is **no** global `tr()` function. Each rule declares a local
   lambda at the top of its `evaluate()` —
   `auto tr = [&](const std::string& en, const std::string& fr) -> std::string { return settings.language == ReportLanguage::French ? fr : en; };`
   (see `MotecSetupAnalyzer.h:796`) — and wraps every user-facing string in `tr(en, fr)`.

For a **symptom detector** instead of a rule, work in `DiagnosticEngine.h`
(`DiagnosticRule` -> `DiagnosticFinding`), register it in
`buildDefaultDiagnosticRegistry()`, and add its label to `ReportLabels.h`.

### When debugging existing rules:
1. Trace from the **rule class** back to its `evaluate()` logic.
2. Verify that the `DataProvider` is receiving the correct alias values (check `buildDataProviderFromLap`).
3. Check if the threshold in `AnalysisSettings` matches the value in `g_thresholds` / `thresholds.ini`.
4. If a value is wrong rather than missing, check the `mapping.json` row's `factor` / `offset`
   before touching C++ — unit conversion is data, not code.

### When writing Unit Tests:
- Focus on **Alias Resolution** (ensuring mapping works via `DataProvider::getValue`).
- Focus on **Rule Logic** (verifying thresholds and `AnalysisResult` output).
- Focus on **Registry Integrity** (ensuring new rules don't break existing ones).
- Add a harness under `scripts/` and register it in `run_tests.ps1` (`$HARNESS`). Run
  `scripts\build.ps1` (must print `BUILD OK`) and `scripts\run_tests.ps1` (currently **19**
  harnesses, all passing).
- **Never put `update`, `install`, `setup` or `patch` in a harness exe name.** The Embarcadero
  linker embeds `requestedExecutionLevel=highestAvailable` based on the output name, and the
  harness then "fails with exit 1" with an **empty** log; only `Start-Process` reveals that it
  needed elevation. Hence `release_info`, not `self_update`.
- `ReleaseInfo.cpp` in a console harness links with `rtl.lib vcl.lib cp32mt.lib winhttp.lib
  rtle.lib` — `vcl.lib` alone leaves `__InitVCL` / `__ExitVCL` unresolved out of
  `cp32mt.lib|crtlvcl`.
- Never bind a pointer returned by a function that returns a container by value
  (`findById(run(lap), …)`) — the temporary dies and you get an access violation at exit plus
  arbitrary earlier failures. Bind the vector to a named local first.

## 12. Reference Documents

| Document | Purpose |
|----------|---------|
| [`docs/DATA_MAPPING_SPEC.md`](./docs/DATA_MAPPING_SPEC.md) | Technical specification of the mapping layer and data flow (§4.7 = the `feed` flag and `VERIFY` inventory) |
| [`docs/NEW_ALERT_PROCEDURE.md`](./docs/NEW_ALERT_PROCEDURE.md) | Step-by-step guide for creating new diagnostic rules |
| [`docs/TUNING_RECOMMENDATIONS.md`](./docs/TUNING_RECOMMENDATIONS.md) | Telemetry-based setup checks & warnings (decision aid, not universal values) |
| [`docs/channels/Channel_Correspondence.md`](./docs/channels/Channel_Correspondence.md) | Cross-reference table AC EVO <-> AMS2 channel names (+ per-sim channel inventories in the same folder) |
| [`docs/Motec_data_analyser_reflexion/Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md`](./docs/Motec_data_analyser_reflexion/Motec_data_analyser_Stage2_Corner_Behaviour_Lap_Tendency.md) | **Authoritative Stage 2 spec**: track-corner segmentation, corner-scoped evidence, and the lap-tendency resolver that balances one setup across all corners. Physics-based, no ML. Supersedes the four ATNAS docs in that folder |
| [`docs/IMPLEMENTATION_PLAN_DIAGNOSTIC_ENGINE.md`](./docs/IMPLEMENTATION_PLAN_DIAGNOSTIC_ENGINE.md) | Design notes behind the `diag::` detector layer |
| [`docs/LIVE_CAPTURE_FRAME_SYNC_PLAN.md`](./docs/LIVE_CAPTURE_FRAME_SYNC_PLAN.md) | Frame-sync / adaptive-interval design for the live capture threads |
| [`docs/plan_live_export_ld.md`](./docs/plan_live_export_ld.md) | Live session → `.ld` / `.ldx` export (`SessionRecorder`, `LdEncoder`) |
| [`docs/REMEDIATION_PLAN.md`](./docs/REMEDIATION_PLAN.md) | The P0/P1/P2 remediation plan driving the current commit sequence |
| [`docs/RELEASE_PROCEDURE.md`](./docs/RELEASE_PROCEDURE.md) | Agent-facing release procedure: version bump → build → two-file dist commit (private `release` + public `-Releases`) → publish GitHub Release with exe asset on the **public** repo only → unauthenticated feed verification. The app's self-update reads ONLY releases of the public `jducable00-gif/MotecDataAnalyser-Releases` |
| [`.ai/skills/AGENTS.md`](./.ai/skills/AGENTS.md) | Toolchain, build & debug reference |
