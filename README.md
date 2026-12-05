# image2x-Extension-GUI

Rebuild derived from Aaron Feng's Waifu2x-Extension-GUI, renamed as
image2x-Extension-GUI for distinguishing purpose, but also clearly stating that
this is a fork.

Linux is the only supported platform. The Qt build defines no platform macros,
and the Windows and macOS build targets and their engine binaries are gone.

## Structure

```
├── vendor/                          ← Upstream baseline (not our code)
│   └── w2x-v3.41.01-beta/          ← Pristine original source (diff baseline)
├── src/                             ← Our project
│   ├── image2x-core/                ← Rust business core and IPC backend
│   │   └── src/                     ← ipc, runtime, engines, media, image, compat,
│   │                                  state, files, install, platform
│   ├── image2x-ui/                  ← Qt presentation client
│   │   ├── app/ presentation/ widgets/ ipc/
│   │   ├── media/ services/ resources/ translations/
│   │   ├── engine_legacy/           ← Engine integrations and model registry
│   │   ├── test_support/            ← MODELS.md model license boundaries
│   │   └── Waifu2x-Extension-QT.pro
│   ├── engine-build/                ← Source builds for Anime4K and Waifu2x Converter
│   ├── scripts/                     ← Model download, runtime install, matrix tests
│   └── tests/                       ← Qt logic and model test runners
├── flatpak/                         ← Flatpak manifest and metadata
├── README.md                        ← You are here
└── CHANGELOG.md
```

## Building

```bash
cd src

# Download open-source models (one-time):
./scripts/download_models.sh

# Build the Rust core:
cargo build --release --locked --manifest-path image2x-core/Cargo.toml

# Build the Qt client:
mkdir build && cd build
qmake ../image2x-ui/Waifu2x-Extension-QT.pro
make -j$(nproc)

# Generate catalogs beside the executable.
for ts in ../image2x-ui/translations/language_*.ts; do
  qm="$(basename "${ts%.ts}.qm")"
  lrelease "$ts" -qm "$qm"
done
```

The client launches `image2x-core` from its own directory and talks to it over
a local socket, so place the built binary beside the GUI executable.

## Linux runtime

The Qt executable needs inference runtimes and public model files in addition
to Qt libraries. Install the pinned, checksum-verified distributable bundles
for the complete public still-image matrix under `dependencies/distributable/`:

```bash
./scripts/install_linux_runtime.sh /path/to/application-directory
```

This creates the `dependencies/distributable/` tree beside the executable.
Still images run on waifu2x-ncnn-vulkan, srmd-ncnn-vulkan, realsr-ncnn-vulkan,
realesrgan-ncnn-vulkan and realcugan-ncnn-vulkan, plus Anime4K and Waifu2x
Converter. Frame interpolation uses RIFE, IFRNet, CAIN and DAIN. Caffe is an
optional source install, built from the in-app button or with
`image2x-core --install-optional-caffe --runtime-directory <dir>`.

Video and GIF/APNG processing run through the Rust backend, and segmented video
jobs resume from their last committed checkpoint. The application validates the
selected engine and exact model directory before processing and reports this
same repair command when assets are missing.

The first-run download panel offers two choices: distributable components,
or distributable components plus proprietary W2xEX models. Proprietary files
are kept separately under `dependencies/non-free/` and are never included in
the distributable set.

Run the complete public still-image matrix against an installed bundle with:

```bash
./scripts/test_linux_model_matrix.sh /path/to/application-directory /path/to/input.png
```

## Flatpak

The Flatpak manifest packages the GUI and Rust core only. Public distributable
engines/models and proprietary models remain outside the OSTree app payload and
are downloaded into the persistent `dependencies/distributable/` and
`dependencies/non-free/` directories through the in-app component panel.
Flatpak updates therefore reuse unchanged OSTree objects instead of replacing
the whole application payload.

The Flatpak Pages workflow builds and publishes a signed OSTree repository.

For a separate disposable build environment:

```bash
flatpak-builder --user --install --force-clean \
  build-flatpak flatpak/com.aipbs.Image2xExtensionGUI.yml
```

## Models

**Open-source models** (349 files, MIT/BSD) — pulled from our GitHub Releases:
```bash
./scripts/download_models.sh
```
Auto-detects the latest `open-model-set-*` release from `AIPBS/image2x-Extension-GUI`.

**Proprietary W2xEX models** (18 files, Aaron Feng) — extracted from the official release:
```bash
./scripts/download_non_free_models.sh --latest
```
These are NOT redistributed. The script downloads the official release directly
from Aaron Feng's repo and extracts only the model files.

The application scans `vendor/models-non-free/` next to the source tree. For a
build stored elsewhere, set `IMAGE2X_PROPRIETARY_MODEL_ROOT` to that directory
before launching the application.

To store proprietary models in the persistent model cache instead, set
`MODEL_OUTPUT_DIRECTORY` when running the downloader:

```bash
MODEL_OUTPUT_DIRECTORY=/var/cache/image2x-models/non-free \
  ./scripts/download_non_free_models.sh --latest
```

## License

| Files | License |
|-------|---------|
| Original Aaron Feng files (`vendor/w2x-v3.41.01-beta/`) | GNU AGPL v3 |
| New Rust and UI files | GNU AGPLv3 |

Existing inherited Qt files retain their original copyright and header notices.
New files created during the Rust migration use the standard GNU AGPLv3 header
without an additional permissive exception.
> Check out [LICENSE](LICENSE) for the governing license text.
