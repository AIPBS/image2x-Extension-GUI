# Change log

## [Unreleased]

### Removed
- Drop Windows and macOS support, including their platform branches, engine
  binaries and build targets. Linux is the only supported platform.
- Remove the write-only running-worker counter and its mutex; the queue watch
  answers from the core's own slot table.

### Changed
- Keep device verification responsive and discard outdated results.
- Move queued job execution and startup preflight into the Rust core.
- Move Caffe and frame-interpolation device verification into the Rust core.
- Move processing choices and live picture and animation device allocation into
  the Rust core, retaining compatibility with earlier allocation requests.
- Move animated PNG planning and completion handling into the Rust core, and
  reuse start-time animation settings for runtime preflight.
- Preserve picture processing errors when cleanup also fails.
- Let the Rust core classify completed video outcomes.
- Move still-picture processing and final output handling into the Rust core.
- Move saved-list snapshot validation and restore decisions into the Rust core.
- Move the frame-interpolation engine rows and the image save-format quality
  rule into the cached core widget policy, so the selector handlers apply core
  data instead of switching on the engine or the format index.
- Name the still-slot control widgets, the per-engine GIF device list, the
  converter processor rules and the detected-device row defaults in the cached
  core widget policy, so the Qt owner applies them instead of switching on an
  engine.
- Scan the preflight's image rows for animated PNGs in one core request instead
  of one request per row, and drop the unused per-row detection helper.
- Apply classic compatibility results as declared checked/passed values, take
  the component-install poll interval and its silence limit and the
  compatibility poll wait from the core, and remove the English report text,
  installer status line and software-device sentence the core no longer words.
- Move animation settings blocks and model lists into the cached core widget
  policy; the GIF settings reader applies the row instead of switching on the
  engine index.
- Decide proprietary-policy validity and whether any component download is
  required in the Rust backend.
- Leave cancellation outcome confirmation to the core's cancellation token
  instead of re-checking a reported success in the socket client.
- Move the animation completion classification and the Anime4K/Converter
  forced-retry cycle into the Rust backend, so the core answers destruction
  before a file is touched and counts every accepted retry itself.
- Dead members and empty compatibility handlers removed after the move into the
  Rust core.
- Declare the per-kind request deadlines and the default frame engine in the
  Rust backend, drop the request builders and reply checks that repeated those
  guarantees, and remove the socket-client wrappers no caller used.
- Move video planning for the Waifu2x/SRMD, RealSR and Real-ESRGAN upscalers,
  the interpolation paths and the IFRNet frame arguments into the Rust backend.
- Drop the duplicate Waifu2x Converter and Caffe video pipelines, which the
  Rust upscale job already owns.
- Move compatibility result decisions, including validated snapshot states,
  classic-engine rules, unsupported-option states and probe event messages,
  into the Rust backend.
- Move runtime preflight, force-retry routing, the stop watchdog decision and
  the finish-action countdown into the Rust backend.
- Move queue row preparation, including auto-skip, animated PNG availability,
  custom-resolution records and worker selection, into the Rust backend.
- Move component-install acceptance and compatibility suite success decisions,
  and drop the unreachable recommendation block, in the compatibility view.
- Move runtime and model record mirrors, capability lists, request budgets, and
  backend reply validation out of the socket client and into the Rust backend.
- Move multi-GPU device rules, Anime4K device parsing, GIF engine choice and
  still-image alpha probes into the Rust backend.
- Move queue worker choice, per-row thread counting, force-retry windows, and
  finish/stop settlement into the Rust backend.
- Move GPU cursor selection, Real-CUGAN frame-engine options, video output
  flags, media retry totals and animated PNG geometry into the Rust backend.
- Move the animated-PNG engine, denoise-source and engine-settings decisions to
  the shared GIF plan, and the video "interpolate this job" gate with its VFI
  settings into the video plans, in the Rust backend.
- Split the Rust core into a nested module tree for IPC, runtime, engines,
  media, image, compatibility, state, files, install and platform, with no
  directory holding more than six source files.
- Add optional Linux Caffe source installation and parallel multi-GPU frame processing.
- Add Linux Anime4K processing for images, animations, and video.
- Add Linux Waifu2x Converter processing for images, animations, and video.
- Move compatibility selection and GPU detection into the Rust backend.
- Enable Linux video frame interpolation with resumable segmented processing.
- Interrupt the active queue when the backend stops.
- Preserve video retry isolation, silent audio handling, and cache recovery.
- Preserve selected video retry counts and report retained recovery files.
- Correct video bitrate and fractional resolution handling, and validate resumable caches.
- Preserve segmented video timing and report retained recovery caches.
- Move Linux video upscaling workflows into the Rust backend.
- Move Linux GIF and APNG processing workflows into the Rust backend.
- Route still-image Force Retry through the Rust processing jobs.
- Add Real-CUGAN still-image multi-GPU selection and Linux Waifu force retry.
- Keep SRMD still-image staging when cleanup cannot be confirmed.
- Move Linux still-image upscaler workflows into the Rust backend.
- Separate Real-CUGAN image options from output and retry settings.
- Move Linux video resolution correction and waifu2x still-image stage planning
  into the Rust backend.
- Move Linux video and animation media operations into the Rust backend.
- Move Linux Real-CUGAN still-image stage planning into the Rust backend.
- Move Linux file discovery, queue operations, and selected file actions into
  the Rust backend.
- Move Linux queue eligibility and initial progress planning into the Rust
  backend.
- Move Linux video segment, bitrate, resize, and audio planning into the Rust
  backend.
- Move settings storage and queue restoration decisions into the Rust backend.
- Move worker admission, frame retry planning, and video checkpoint decisions
  into the Rust backend.
- Move output placement and queue lifecycle decisions into the Rust backend.
- Move Linux image inspection, resizing, and output encoding into the Rust
  backend.
- Move component installation and update-check decisions into the Rust backend.
- Move component downloads, extraction, and installation into the Rust backend.
- Move video resume and segment-selection decisions into the Rust backend.
- Move queue phase, progress, and completion planning into the Rust backend.
- Move Linux animated PNG workflow planning into the Rust backend.
- Move queue advancement and finish-action execution into the Rust backend.
- Add Windows backend transport and route image and video inspection through it.
- Move progress, frame validation, and service decisions into the Rust backend.
- Move Linux settings upgrade and reset decisions into the Rust backend.
- Move compatibility GPU and CPU fallback decisions into the Rust backend.
- Move Linux compatibility planning, utility checks, and component installation
  coordination into the Rust backend.
- Move Linux compatibility suite scheduling and GPU diagnostics into Rust.
- Move Windows compatibility checks into the Rust backend.
- Move resolution selection and progress counting into the Rust backend.
- Move platform file handling and finish-action policy into the Rust backend.
- Move directory enumeration and file monitoring into the Rust backend.
- Move input discovery and duplicate detection into the Rust backend.
- Move current-file progress monitoring and finish-action sequencing into Rust.
- Move image-processing output naming into the Rust backend.
- Move settings backup and saved-file warning decisions into the Rust backend.
- Keep custom-resolution records and finish-action coordination in Rust.
- Resolve engine identity (engine, model, runtime directory and executable for each selector position) from the Rust core instead of five separate copies in the Qt client.
- Move settings document ownership into the Rust core, which defines, validates and migrates every stored key and reads and writes the existing INI format unchanged, so a settings file written by an earlier build still loads.
- Derive image options (effective retry count, scale labels, GPU selection normalisation and retry budgets) in the Rust core instead of the Qt builders.

### Fixed
- Real-CUGAN video upscaling now runs when selected; the video selector
  previously offered it while the planner refused it as unavailable.
- Avoid repeating video preparation for interpolation segments.
- Handle empty final video interpolation segments.
- Fix packaged RIFE model selection, interpolation retry settings, and automatic UHD notices when processing fails.
- Stop Linux image jobs through the backend and retain outputs when cleanup
  cannot be confirmed.
- Keep progress updates and remaining-time estimates consistent across runs.
- Stop processing when image transparency inspection fails.
- Keep runtime discovery responsive and preserve valid cached donation images.
- Use consistent proprietary model locations for compatibility checks.
- Preserve disabled transparency detection and report missing image dimensions.
- Correct image-dimension error handling and restore the Linux application build.
- Stop video assembly when required frame inspection fails.
- Report video assembly errors instead of treating an old output as successful.
- Preserve valid discoveries when another selected path fails.
- Keep apply-to-all resolution changes consistent when the file list changes.
- Recognize uppercase image extensions when calculating custom resolutions.
- Show untested compatibility fallbacks as not tested.
- Avoid creating a shutdown recovery marker before the backend receives the request.
- Keep component installation recoverable after unrelated backend errors.
- Prevent old settings backups from being reapplied after reset or migration.
- Report automatic settings-save failures and keep migration paths consistent.
- Preserve the current queue when loading a saved list fails.
- Stop image processing when output conversion fails.
- Report interrupted compatibility checks and unavailable installer status clearly.
- Reject invalid Windows compatibility outputs and mark untested checks clearly.
- Restore translated compatibility and installer messages.
- Report directory-listing failures and preserve frame folders on replacement errors.
- Preserve compatibility results on inventory refresh and complete Chinese translations.
- Refresh existing compatibility results when the language changes.
- Keep previous compatibility results when a suite is incomplete or cancelled.
- Preserve the saved queue and report uncertain shutdown outcomes.

## v1.6.1 (2026-10-14)

### Fixed
- Generate the Qt build file in the directory used by the Flatpak build and
  install commands.

## v1.6.0 (2026-10-14)

### Changed
- Route the existing Linux CAIN and DAIN frame-processing paths through Rust
  model validation, bounded execution, retries, and Stop cancellation. Preserve
  CAIN's repeated 2x passes and DAIN's requested-multiplier single pass, with Qt
  progress reporting and final frame decoding.

### Fixed
- Preserve the zero-padded frame filename pattern when passing Linux frame
  jobs to RIFE, IFRNet, CAIN, and DAIN.

## v1.5.0 (2026-10-14)

### Changed
- Run Linux frame-engine GPU-detection probes through Rust supervision using
  structured arguments and discovered runtimes instead of direct Qt launches.

### Fixed
- Reject CPU selections and software Vulkan rendering as frame-engine GPU
  detection results; require a successfully decoded output image.
- Match probe results to the requested GPU ID rather than the first reported
  device, and drain engine logs during execution to prevent pipe-buffer hangs.
- Prepare distinct temporary PNG inputs for GPU detection instead of relying
  on missing JPEG files beside the installed application.

## v1.4.0 (2026-10-14)

### Changed
- Route the Linux RIFE frame-interpolation path used by video processing through
  Rust runtime validation, bounded execution, retries, and Stop cancellation.
  Preserve Qt progress reporting, successive interpolation passes, and final
  frame decoding.

### Fixed
- Keep the selected RIFE engine, model, and settings fixed for all passes of an
  active job so later UI changes cannot switch its execution route.

## v1.3.0 (2026-10-14)

### Changed
- Route Linux IFRNet frame-interpolation passes through the Rust backend for
  runtime and model validation, bounded execution, retries, and numbered-frame
  output checks. Qt retains progress presentation and final image decoding.
- Route Linux IFRNet GPU-detection probes through Rust process supervision.

### Fixed
- Forward Stop requests to active Linux IFRNet frame jobs, terminate supervised
  engine processes, and wait for cleanup before removing output frames.
- Include the required Rust backend beside the GUI in Linux release bundles,
  and run its checks before uploading the tested release binaries.

## v1.2.0 (2026-10-09)

### Changed
- Run standalone CI for unreleased changes, and let the release workflow use
  successful CI as its prerequisite before creating a tag and GitHub Release
  for a new versioned changelog section.
- Add a first-run component download panel with separate distributable and
  non-free choices, persistent component directories, progress reporting, and
  later install buttons when components are missing.
- Publish a signed Flatpak OSTree repository to GitHub Pages so app updates are
  incremental without adding SDK/runtime storage to the project workspace.

## v1.1.0 (2026-09-21)

### Added
- Add the Linux hardware-GPU matrix runner for every installed public,
  proprietary, and frame-interpolation model row.
- Record model-level GPU output validity separately from CPU fallback results.

## v1.0.0 (2026-09-21)

### Added
- Complete the Linux Rust business-core boundary for runtime and model
  discovery, availability, compatibility execution, process supervision, and
  staged still-image job orchestration.
- Keep Qt focused on widgets, user input, progress, and result presentation.

### Fixed
- Discover all 9 authorized proprietary W2xEX model pairs from the persistent
  Linux cache, including dotted model names.
- Restore the Linux UI after still-image completion without entering the
  Windows-only task cleanup path.

## v0.9.10 (2026-09-21)

### Fixed
- Restore Linux UI controls after a still-image job finishes instead of
  entering the Windows-only tasklist cleanup loop.
- Deliver processing-finished UI cleanup through the Qt main-thread queue.

## v0.9.9 (2026-09-21)

### Changed
- Move SRMD, RealSR, Real-ESRGAN, and Real-CUGAN Linux still-image scaling
  stages and retry orchestration into the Rust image-job executor.

## v0.9.8 (2026-09-21)

### Changed
- Move Waifu2x Linux still-image multi-stage scaling and retry orchestration
  into the Rust staged image-job executor.

## v0.9.7 (2026-09-21)

### Changed
- Add Rust-owned staged image-job execution with retry and output validation
  behind the typed Linux image IPC boundary.
- Add protocol and process tests for staged image jobs.

## v0.9.6 (2026-09-21)

### Changed
- Add a typed Rust `process_image` IPC request for supported Linux still-image
  engines. Rust now validates the selected runtime and exact model record before
  spawning the engine.
- Route Waifu2x, SRMD, RealSR, Real-ESRGAN, and Real-CUGAN still-image jobs
  through the typed Rust image-job boundary.

## v0.9.5 (2026-09-21)

### Changed
- Route supported Linux compatibility and still-image runtime selection
  through Rust runtime and model records over the private IPC boundary.
- Route Linux compatibility plugin checks through Rust process supervision,
  including stdout-only probes.

### Fixed
- Discover authorized proprietary W2xEX model pairs from the persistent Linux
  cache, including model names containing dots, and expose all 9 available rows.
- Refresh proprietary availability after Rust runtime discovery completes.

## v0.9.4 (2026-09-20)

### Changed
- Use the persistent machine-local GPU cache for the public Linux model matrix
  when running under WSL, while leaving native Linux on its system Vulkan driver.

## v0.9.3 (2026-09-20)

### Changed
- Keep compatibility results scrollable so the progress bar and Start button
  remain visible.
- Align optional proprietary W2xEX model rows in three columns with the public
  compatibility results.
- Route Rust-owned CPU compatibility checks through the installed software
  Vulkan ICD while keeping llvmpipe and other software devices out of GPU
  results.
- Parse the whitespace used by Vulkan engine device reports so GPU and CPU
  compatibility results are not falsely reported as missing a device.

## v0.9.2 (2026-09-20)

### Fixed
- Allow the proprietary downloader to write directly to the persistent
  model cache instead of requiring model files in the source tree.

## v0.9.1 (2026-09-20)

### Fixed
- Keep the proprietary model section interactive when only some model files
  are missing; disable only unavailable model rows.

## v0.9.0 (2026-09-20)

### Changed
- Separate public and proprietary compatibility sections. Proprietary W2xEX
  rows now appear only when their authorized model files are detected and are
  tested through the installed Linux Real-ESRGAN runtime.
- Grey out unavailable proprietary rows and show the command needed to obtain
  the optional model files without bundling or redistributing them.
- Load translation catalogs from both standard build layouts and fall back to
  English without repeatedly showing a missing-file modal.
- Route generic Linux compatibility-engine checks through the Rust backend over
  the private Unix-socket JSON Lines protocol, while retaining Qt image decoding
  as the final artifact check.
- Remove the project-level permissive license exception. New files created by
  the Rust migration use standard GNU AGPLv3 headers without an additional
  permissive exception.
- Preserve existing Aaron Feng and AIPEAC header notices in inherited Qt files
  during the migration.

### Fixed
- Pin the regenerated public model archive checksum used by the Linux runtime
  installer.

## v0.8.2 (2026-09-18)

### Fixed
- Restore executable permissions on tested binaries before packaged release
  model validation.

## v0.8.1 (2026-09-18)

### Fixed
- Track the real `ui_routing.h` source instead of excluding it as a generated
  Qt header.
- Cache Rust build output and support private helper-release credentials in the
  release workflow.
- Cache downloaded public runtime and model archives during release packaging.

## v0.8.0 (2026-09-17)

### Added
- Bundle the native GPU support helper and offer Linux/WSL GPU diagnosis after
  a failed compatibility report.

## v0.7.0 (2026-09-17)

### Added
- Add reusable Qt logic, UI-policy, and packaged model test executables.
- Add separate regular-test and release workflows.
- Bundle the public Linux runtimes and model files in release artifacts while
  leaving device-specific Vulkan drivers to the installed system.

## v0.6.1 (2026-09-17)

### Fixed
- Show GPU and CPU compatibility controls for every engine result row.

## v0.6.0 (2026-09-17)

### Added
- Install every public Linux engine runtime required by the still-image model
  matrix from pinned, checksum-verified upstream archives.
- Add a reproducible 33-row Linux still-image model matrix runner.

## v0.5.0 (2026-09-17)

### Added
- Show separate GPU and CPU compatibility results for Vulkan engines.
- Fall back to a CPU compatibility check when the GPU check fails while
  keeping the GPU result manually selectable.
- Install every public Linux engine runtime required by the still-image model
  matrix from pinned, checksum-verified upstream archives.
- Expose the staged Linux Real-ESRGAN and Real-CUGAN image engines.
- Validate the selected Linux engine and exact model directory before processing.
- Require all three Waifu2x NCNN Vulkan model directories during Linux installation.
- Keep unsupported Real-CUGAN denoise levels disabled for each model variant.

### Fixed
- Bound Linux Compatibility Test engine waits, clean up timed-out processes, and use valid representative inputs and model arguments.

## v0.4.3 (2026-09-11)

### Fixed
- Use Qt image encoding on Linux instead of waiting for the Windows-only format converter, keeping the GUI responsive after processing.

## v0.4.2 (2026-09-11)

### Fixed
- Use the first Vulkan device for Linux Waifu2x processing because the CPU backend crashes in the supported runtime.

## v0.4.1 (2026-09-11)

### Changed
- Print Linux still-image engine launch, heartbeat, and exit diagnostics to stderr.

### Fixed
- Use Qt image encoding for Linux PNG preprocessing instead of waiting on the Windows-only converter.
- Skip the Windows-only APNG probe on Linux so still-image processing can reach the selected engine.
- Separate Linux engine arguments correctly so the selected model options are parsed by the runtime.

## v0.4.0 (2026-09-11)

### Added
- Wire Linux still-image dispatch and runtime/model validation for SRMD, RealSR, Real-ESRGAN, and Real-CUGAN.
- Add IFRNet to the frame-interpolation engine dispatch.

### Fixed
- Resolve packaged Linux engines under `dependencies/engines` while retaining the legacy flat-layout fallback.
- Use platform-correct executable names in the newly supported engine paths.

## v0.3.5 (2026-09-11)

### Added
- Show Compatibility Test results and Linux installation guidance in a large, scrollable popup window.

## v0.3.3 (2026-09-10)

### Added
- Tell Linux users which package-manager packages or application runtimes are needed when Compatibility Test checks fail.
- Install APNG tools in Linux CI so the APNG compatibility check is covered by the build environment.

## v0.3.2 (2026-09-10)

### Added
- Run Linux Compatibility Test checks for the installed RealSR, SRMD, Real-ESRGAN, Real-CUGAN, RIFE, CAIN, DAIN, and IFRNet runtimes.

### Fixed
- Report every visible Compatibility Test option and match the progress bar to all 26 checks.
- Use the CPU backend for supported Linux waifu2x processing when automatic Vulkan-device selection stalls in the test sandbox.
- Show a final Compatibility Test summary in the log so every checked and unchecked option has an explicit result.

## v0.3.1 (2026-09-10)

### Added
- Test installed FFmpeg, FFprobe, ImageMagick, Gifsicle, and SoX binaries in the Linux Compatibility Test using writable temporary inputs and outputs.

## v0.3.0 (2026-09-10)

### Fixed
- Run Linux Compatibility Test input and output files from the writable application-data directory, allowing the test to complete in the read-only Firefire application sandbox.

## v0.2.0 (2026-09-10)

### Changed
- Widen the Aspect Ratio chooser so its full option labels remain visible.

### Added
- Add a Browse button next to Output path (Folder) for selecting the output directory.
- Ask first-time users whether to run the Compatibility Test, then open and start it only when they choose Yes.

### Fixed
- Show Compatibility Test controls on their actual tab after Links is moved to the end of the tab bar.

## v0.1.4 (2026-09-10)

### Fixed
- Make Files List controls visible and usable when their inherited icon assets are unavailable.
- Use the built-in file chooser when adding files on Linux Wayland.

## v0.1.3 (2026-09-09)

### Changed
- Compatibility Test result checkboxes can now be selected manually.
- Remove the Compatibility Test separator that crossed the final engine options.
- Point the settings-panel website actions at this project's repository and hide Top Supporters.

### Fixed
- Check for updates against this project's GitHub Releases instead of upstream update files and release links.

## v0.1.2 (2026-09-08)

### Added
- Linux runtime dependency layer for the supported waifu2x-ncnn-vulkan still-image workflow.
- Checksum-verified installer for the pinned upstream Linux waifu2x-ncnn-vulkan runtime and models.

### Fixed
- Prevent an infinite startup recursion when the application cannot create or replace `settings.ini`.
- Store settings in the per-user application configuration directory so read-only installations start normally.
- Remove stale Qt auto-connect warnings while preserving the visible Real-ESRGAN tile-size controls.
- Linux jobs now fail before processing with a repair command when their supported runtime is missing, rather than waiting indefinitely for a missing engine executable.
- Center application message dialogs on the main window, and make the language prompt dismissible.
- Show the first-run language dialog after the main window is mapped so startup does not stall on Wayland.
- Remove the obsolete Japanese instruction from the English, Simplified Chinese, and Traditional Chinese language picker.
- Skip the unsupported automatic full compatibility suite on Linux so startup and shutdown do not remain stuck on its 70% progress step.
- Make the manual Linux compatibility test exercise the installed still-image runtime and always finish instead of running the unavailable Windows engine checks.
- Show the Compatibility Test controls on the correct tab after the Image Settings tab was added.
- Keep Compatibility Test separators, section headings, and results in distinct layout rows.
- Use image2x-Extension-GUI branding in the main window title and startup log.
- Replace the inherited Donate page with a final Links page for the code and upstream repositories, and remove donation prompts.

## v0.1.1 (2026-08-02)

### Added
- **GitHub Actions CI** (`.github/workflows/build.yml`) — compiles the Linux bundle on `ubuntu-latest` (Qt5), bundles Qt runtime libs + plugins so the artifact runs on machines without Qt dev packages, uploads the binary as an artifact, and runs an offscreen smoke test.
- **Self-contained bundle** — RPATH + `qt.conf` set on the binary and all bundled libs/plugins, so `./Waifu2x-Extension-GUI` runs directly without a wrapper script or `LD_LIBRARY_PATH`.
- **GitHub Release publishing** — push a `v*` tag (or run the workflow manually with `publish_release`) to create a Release with the Linux bundle attached. Models are not bundled; download them via `src/scripts/download_models.sh`.

## v0.1.0 (2026-07-27) — Initial reconstruction

### Baseline
- Aaron Feng `v3.41.01-beta` (AGPLv3) — last published open-source code
- Aaron Feng `v3.139.01`— check what opensource models they are current using

### Added
- **Real-ESRGAN NCNN engine** (`realesrgan_ncnn_vulkan.cpp`) — 22 models, 8 custom W2xEX mapped
- **Real-CUGAN NCNN engine** (`realcugan_ncnn_vulkan.cpp`) — 42 models, SE / Pro / Nose
- **RIFE v4.x engine** (`rife_v4_ncnn_vulkan.cpp`) — 13 model variants
- **IFRNet NCNN engine** (`ifrnet_ncnn_vulkan.cpp`) — 6 model variants
- **CAIN / DAIN NCNN engines** — stubs
- **RTX Super-Res** (`rtx_superres.cpp`) — NVIDIA driver API stub
- **NVIDIA Maxine** (`nvidia_maxine.cpp`) — Video Effects SDK stub
- **Image Settings tab** (`mainwindow.ui`) — GIF / APNG / WebP quality, transparency
- **6 new compatibility test entries** — Real-ESRGAN, Real-CUGAN, IFRNet, RTX, Maxine, APNG
- **Cross-platform** (`platform_compat.h`, updated `.pro`) — Linux / Windows / macOS, C++17
- **Model registry** (`engine_registry.h`) — 179+ model weight mappings
- **`download_models.sh`** — fetch open-source models from GitHub Releases
- **`download_non_free_models.sh`** — extract proprietary models from official release

### Modified from v3.41.01-beta
- `mainwindow.ui` (+337 lines) — engine sub-tabs, Image Settings tab, compat entries
- `mainwindow.h` (+71 lines) — 40+ new method declarations
- `Waifu2x-Extension-QT.pro` — cross-platform build, new source files

### License
- Original files: AGPLv3 (Aaron Feng 2020–2021)
- New files: AGPLv3 + permissive exception (AIPEAC 2026)
