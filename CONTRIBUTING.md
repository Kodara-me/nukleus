# Contributing to Nukleus

Every new install and explicit rename requires nonblank server-saved displayName
(1–256 trimmed characters). Missing new names and empty renames are rejected. New installations choose an unused filename (numeric
suffix on collision), keeping atomic no-overwrite publication and separate
companion directories. Changing displayName never changes the model ID or files.

Prompt enhancement executes an installed LLM GGUF model through the optional
llama-completion executable; set NUKLEUS_LLAMA_COMPLETION to override its path.
It uses standard LLM recommendations (temperature, topP, contextLength, maxTokens)
and permits a per-job systemPrompt. Tests cover overrides, failures, timeouts and
disconnect recovery with a subprocess fixture, without model weights or a GPU.
No Python worker or optional Python dependency is required.

text.chat runs through two engines: a managed `llama-server` (default; set
NUKLEUS_LLAMA_SERVER to override, NUKLEUS_LLAMA_SERVER_IDLE_SECONDS for the idle
unload) and the llama-completion path above. `LlamaServerRunner` owns the
server process. Tests never start the real server: `nukleus-fake-llama-server`
(tests/fakes/FakeLlamaServer.cpp) records launches and requests and simulates slow
loads, load failures, context overflow, crashes and hangs through marker files.

`ffmpeg` is an optional runtime tool (set NUKLEUS_FFMPEG to override) that
post-processes video jobs; `FfmpegRunner` owns its process and builds its
arguments, and is meant to be reused by later post-processing steps. Tests never
run the host's ffmpeg or `sd-cli`: `nukleus-fake-tool` (tests/fakes/FakeTool.cpp)
stands in for both, records its arguments and fails or hangs on request.

`NUKLEUS_LORA_TRAINER` names the LoRA trainer (kohya-ss/sd-scripts with its `venv`) that `lora.train` runs;
`LoraTrainerRunner` starts it through `ProcessTree`, which owns the trainer's whole process tree (a job
object on Windows, a process group on Linux) and stops it at every end of a job. Tests never need the
real trainer: `nukleus-fake-lora-trainer` (tests/fakes/FakeLoraTrainer.cpp) is copied into a fake trainer
directory as the `venv` Python, records the arguments, environment and dataset it received, and fails,
holds or leaves a child process running through control files. It needs no POSIX shell, so the
tests that use it run on Windows too.

The service, the web service and `nukleusctl` are C++20 on Boost (Asio, Beast, Process v2), nlohmann-json, libcurl, libpng and libjpeg. The manager is C17 on GTK 4, libadwaita, libsoup 3, json-glib and libsecret. None of them links Qt. The README's [Build](README.md#build) section lists the packages of each distribution. `sd-cli` is required on a machine that performs image work; README's "Runtime tools on Arch Linux" lists the Vulkan AUR packages for `sd-cli` and llama.cpp. Tests never need them.

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Build with the sanitizers too when a change touches C or C++ code; CI does:

```sh
cmake -S . -B build/sanitizers -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_FLAGS=-fsanitize=address,undefined -DCMAKE_CXX_FLAGS=-fsanitize=address,undefined
```

It needs Fedora's `libasan` and `libubsan` packages. `NUKLEUS_BUILD_MANAGER=OFF` leaves the manager out, and `NUKLEUS_BUILD_QT_SDK=ON` adds the frozen Qt SDK and its test, which need Qt 6.5+ and LibArchive.

On Windows the project builds with MSVC: install Visual Studio 2022 Build Tools with the C++ workload, CMake, Ninja and vcpkg, which provides the libraries of `vcpkg.json`. From an "x64 Native Tools" developer shell:

```sh
cmake -S . -B build-msvc -G Ninja -DCMAKE_BUILD_TYPE=Debug ^
    -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build-msvc
ctest --test-dir build-msvc --output-on-failure
```

The manager and the Linux installer tests are not built or registered on Windows. The `NUKLEUS_SD_CLI`, `NUKLEUS_LLAMA_SERVER`, `NUKLEUS_LLAMA_COMPLETION` and `NUKLEUS_FFMPEG` variables name the runtime tools when they are not on `PATH`.

Run the daemon with `./build/src/nukleusd`. Run the manager with `./build/src/nukleus-manager` and the command line with `./build/src/nukleusctl --help`. Use the root installer only for Linux systemd deployments.

The manager keeps its host and window size in `nukleus-manager/settings.ini` of the
configuration directory, and its key in the session's keyring only (`manager-keys`), never
in a file. It reads the settings files of version 0.6.0 and of Kira Service, and removes the
key from them once the keyring holds it. The host accepted last is tried at startup, loopback
without a key by default; the connection dialog opens by itself only when the service refuses
the key, and reconnections in the background never open it. IPv4 or `localhost` input makes a
`ws://` address on port 9384, saved only after authentication. `nukleusctl` reads none of it.
Tests use the key store of `tests/manager/memory-keys.c` and never reach the real keyring.

Image editing uses image-generation models and their existing weights/companions through image.edit. The same generation IDs work for both operations, without an eligibility flag or a separate model category.

Sources are organized by program and by library:

| Directory | Content |
| --- | --- |
| `src/protocol/` | Protocol v3 in standard C++: message types, validation, model options, routing |
| `src/service/` | What the C++ programs share: files, child processes, timers, logs, URLs, WebSocket, command line, Windows service host |
| `src/daemon/` | `nukleusd` |
| `src/client/` | The client side of the protocol, for `nukleusctl` and `nukleus-web` |
| `src/cli/` | `nukleusctl` |
| `src/web/` | `nukleus-web` and its page |
| `src/manager/` | `nukleus-manager`, in C |
| `src/sdk/` | The frozen Qt SDK |

Every executable is built in `build/src/`, where the installers look for it.

`src/service/` is the static library `nukleus-service`. `Log` writes the messages to
`NUKLEUS_LOG_FILE` with a 10 MiB
rotation, on every platform, or to their usual stream. `ServiceHost` is how an executable runs under
the Windows Service Control Manager (`WindowsServiceHost.cpp`, compiled on Windows only):
it reports Start Pending, Running, and Stopped
(with a service-specific exit code after a failed start), and turns a Stop or shutdown
request into the program's own stop on the main thread. From a console it does nothing
and the executable behaves as before; outside Windows it is an empty class. Registering
and removing the services is the installer's work, not the executables'.

To install only the built executables into a CMake prefix, run
`cmake --install build --prefix "$HOME/.local"`. Use
`scripts/install-nukleus.sh` when a complete Linux systemd installation
is required.

`src/sdk` is the Qt SDK of version 0.6.0, frozen until Kaimera leaves Qt: do not change
it, link it from the other programs or add features to it. Its targets are
`Nukleus::Protocol` and `Nukleus::SDK`; Kaimera adds the directory to its own build, and
installed consumers use `find_package(NukleusSdk CONFIG REQUIRED)`. Keep
protocol v3 compatible. Model management preserves optional companion metadata
for Image-generation VAE. LLM MMPROJ files are separately installed Companion entries.
The SDK install method accepts an optional companion URL instead of a SHA-256
checksum. Download checksums are no longer supported. Image models also accept
`companionUrls` (CLIP-L/CLIP-G/VAE), `modelType` (`checkpoint` or `diffusion`),
and an existing opaque `id` to attach files without downloading the primary again.
The legacy VAE GUI exposes this via Optional files; the compatibility CLI exposes `attach` with
`--model-type`, `--clip-l`, `--clip-g`, and `--vae`.

## Web service

`nukleus-web` (`src/web/`) is installed by CMake to `libexec/nukleus/`. It is a minimal
HTTP/1.1 server on Boost.Beast (`HttpServer`) with the access checks and request
limits of its specification, a `Backend` that holds its one connection to `nukleusd`
and reconnects, and a front-end of plain HTML, CSS and
JavaScript in `src/web/ui/`, compiled into the executable by `EmbedFiles.cmake`: no
framework and no build step. Source and `Host` checks live in `HostRules`.

Run it from the build with `./build/src/nukleus-web`; `NUKLEUS_WEB_LISTEN`,
`NUKLEUS_WEB_BACKEND_HOST` and `NUKLEUS_WEB_BACKEND_TOKEN_FILE` configure it (see the
README). `nukleus-web-test` runs the service against a `nukleusd` of its own with fake tools
and drives the HTTP API from loopback, so tests never reach an installed
service; the source-address check is tested through its classification function,
since CI has no non-loopback peer, and the timeouts through a configurable interval.
Check the page by hand at 360 px wide and on a phone browser when the front-end
changes.

## Presets

ModelRouting Protocol types carry English/French labels, preset prefixes
and one ModelAssignment (model plus optional Steps/CFG snapshot) per preset and
per fixed editing quality (Fast/Balanced/Quality, exactly one the default). The
presets dialog lists 1–16 presets under Generation (starting with Photorealism and
Illustration) and the three editing qualities under
Editing, each with its own prefixes. A preset is created with a generated `preset-…` ID;
entries cannot be reordered.
Selecting a preset shows its English/French names, Model/Steps/CFG and prefixes;
selecting an editing quality shows Model/Steps/CFG, its prefixes and its Default
quality checkbox. Model changes initialize the pair
from recommendations or shared defaults; catalogue refresh preserves it. Save
persists manual values; Cancel discards them.

Store version-6 JSON atomically beside model metadata; each preset's
`identityViews` (1, 2 or 4) defaults to 1 for versions 1–4, and versions 4–5
copy their single `editing` assignment into every editing quality. Versions 1–3
stored Fast/Balanced/Quality tiers; parsing keeps each preset's Fast (`-low`)
tier and drops the rest, but keeps all editing tiers, with a permanent one as
the default. Version-1 parsing maps known preset IDs onto the
starter presets and preserves prefixes; missing parameters are filled from
models. Read/migration never writes; explicit Save replaces the file with the
edited presets, omitting retired entries.
Validate unique preset IDs, nonblank bilingual names and finite numeric bounds (Steps 1–200,
CFG 0–100); protect assignments and capabilities, including attachment installs.
Tests cover bilingual labels, legacy reading, persistence, snapshots, preset
addition/removal and draft Save/Cancel with disposable files and local sockets.

Protocol v3 advertises `model-routing`; `model-routing.get/configure` return
completion messages with `routing`, and saves broadcast `model-routing.changed`.
Generation is routed by presetId alone; `qualityId` is rejected. Editing is
routed by an optional `qualityId` resolving that quality's model and Steps/CFG;
its prefixes lead the prompts sent to sd-cli and never pass through an LLM.
Resolve models server-side, reject conflicting modelId and legacy styleId mixing,
validate original prompts, then snapshot prefixes and preset defaults before
upload/queueing. Fill omitted Steps/CFG from the preset's snapshot; explicit valid
job values take precedence. Direct-model requests retain their existing defaults.
Editing adds only its quality's prefixes. Labels include `name` (English) and `nameFr`;
SDK displayLabel uses French for French locales, English otherwise.
Manager uses English names explicitly, even with a French system locale.
The Protocol target propagates MSVC's /utf-8 source encoding so bilingual labels
and consumer tests compile consistently on Windows.
Preserve legacy per-model style APIs/metadata without their management UI.
Deploy service first.

## Manager

The manager is a libadwaita application with the plain theme of the platform, in GObject C
with two-space GNU style. `nukleus-manager-core` holds its code for the program and its tests.
`manager-rules` repeats in C the option rules of `src/protocol`; `nukleus-manager-rules-test`
compares both on the same inputs, so change them together. Original icon artwork and prebuilt PNG sizes are committed under
`assets/icons/`; no image conversion tools are required to build or run.

Manager options use one category-aware form in the details panel and download
modal. Shared defaults and strict wire validation live in the Protocol target's
`ModelOptions` API. Install clients may supply optional `recommendedOptions`;
`configureModel()` replaces a model's complete recommendation object, and
`cancelInstall()` cancels an owned active installation. These APIs do not alter
image job arguments or enable new execution categories.

Category-local `metadata.json` accepts legacy companion strings and new objects
containing `companionFileName`, `companionFiles`, `modelType`, and/or
`recommendedOptions`. Role-specific files live in
`companions/<primary filename>/<role>/<companion filename>`; old single-companion
paths remain valid. Image roles are `clip-l`, `clip-g`, and `vae`. Missing modelType
means a complete checkpoint; choose diffusion explicitly for standalone UNets.
File downloads stage before publication; failures/cancellation preserve an existing
primary and its recommendations, and remove new partial files. Referenced companion
files must be readable and within the primary’s companion directory. Writes preserve
untouched entries and go through a temporary file and an atomic rename. Invalid/unreadable JSON blocks mutation
instead of overwriting metadata. Do not edit users' installed files for tests.

The tests create disposable model stores and local HTTP/WebSocket servers, on ports of
their own; run them with local networking permitted. The main ones:

- `nukleus-behavior-test` plays scenarios against a real `nukleusd` with fake tools and
  compares what a client observes with `tests/protocol/`, recorded from version 0.6.0.
  A difference is a change of protocol v3: do not edit a record to make a test pass.
- `nukleus-service-test`, `nukleus-cli-test` and `nukleus-web-test` cover the daemon's
  code, `nukleusctl` and the web service.
- `nukleus-manager-rules-test` and `nukleus-manager-window-test-*` cover the manager; the
  second runs the window under `xvfb-run`, without a session bus.
- `nukleus-installer-test` and the other script tests install into temporary directories.

For a visual review of the manager:

```sh
mkdir -p /tmp/nukleus-manager-review
NUKLEUS_SCREENSHOTS=/tmp/nukleus-manager-review ctest --test-dir build -R manager-window
```

Check a change of the window at 360 px wide, in light and dark style and with the keyboard
alone.

Generation option validation and backend arguments are covered by a fake sd-cli: no installed model or GPU is used. Tests cover automatic
and explicit sampler/scheduler, CFG precision, malformed/out-of-range options,
prompt-only requests with default dimensions/steps/CFG and no companions,
VAE arguments for direct and uploaded-input jobs, and result
bytes. Rebuild and rerun the Linux installer to update a systemd-installed daemon;
a workspace build alone does not update the running service. The installer
also migrates a deployment made under the former Kira Service name (see
`docs/deployment.md`, "Upgrading from Kira Service"); `nukleus-installer-test` covers it in a staging root.

Model classification uses a top-level `explicitContent` boolean, separate from
recommendations. SDK and Manager install/configure methods accept an optional
final boolean; omission preserves existing classification. The shared Manager
form edits it alongside recommendations. Validate default false, edits, restart
persistence, list/completion responses, invalid boolean rejection, and legacy
metadata preservation using disposable test models.

Image forms select installed VAE companions and eligible LLM text encoders by
opaque IDs in recommendedOptions.vaeModelId/textEncoderModelId. Save canEdit and
canGenerate there with at least one true; missing flags default true. LLM saves
canBeTextEncoder (default false) and the exclusive defaultPromptEnhancer,
defaultPromptTranslator and defaultImageDescriber roles (default false; saving a
role clears it on every other LLM in one metadata write). An LLM's MMPROJ
companion is also loaded with it on llama-server (`--mmproj`), so text.chat can
receive images. The service validates references on installation,
configuration and submission, protects referenced models during pending installs,
and prevents deletion/reclassification until detached. Execution uses --vae/--llm
and the selected LLM's assigned MMPROJ as --llm_vision. CLIP and image-level mmproj
attachments are retained on disk but not passed to sd-cli. Legacy VAE/LLM
attachments remain fallbacks. Clip Skip is removed from model configuration;
legacy request fields remain protocol-compatible. Editing jobs use image.edit.

Manager add/optional-file dialogs offer **Browse…** beside the model and companion
sources. Selected local files are copied by the service through the same staged,
atomic installation workflow as downloads; originals are retained and existing
installed files are never overwritten. Installation requests may use `file://`
URLs only from loopback clients. LAN clients remain restricted to HTTPS sources.
The Manager streams selected files from a temporary localhost HTTP source with
an unguessable per-file URL. The service copies these through its existing download
pipeline, so systemd ProtectHome and PrivateTmp remain enabled. Loopback installation
clients may supply HTTP sources on 127.0.0.1; LAN requests cannot. Model metadata stores managed relative filenames,
never the source paths. No Hugging Face token or login is stored or required for
local imports.

Companions can be removed independently through the Manager's **Optional files…**
dialog. Confirm **Remove** beside an attached role, then choose a new URL or
Browse source and apply the replacement. Removal preserves the primary, other
companions, recommendations and explicit-content classification; queued/active
models and models receiving files cannot lose companions.

Protocol v3 adds `models.companion.delete` with opaque model `id` and companion
`role`, returning `models.companion.delete.completed` with both fields or an error.
SDK/Manager clients expose `deleteCompanion(id, role)` and `companionDeleted`.
Replacement uses the existing attachment install operation; it is a separate step,
so a failed replacement leaves the removed role absent. Legacy single-companion
metadata is supported and updated without discarding unrelated metadata.

Generation failures include the attempted sd-cli command (executable and quoted
arguments), exit code and up to 4096 trailing stderr characters in the job error
message. This diagnostic intentionally exposes the submitting client's prompts
and service-side model/output paths to that client only; successful results and
model listings continue to omit service paths. Commands are displayed as POSIX
shell-quoted text for diagnosis; execution still uses argument lists, never a shell.

Image editing uses the additive protocol-v3 `image.edit` operation and capability.
The SDK exposes `submitEdit(ImageGenerationRequest)` with nonempty instructions
and source image bytes. The daemon resolves an image-generation model and its optional
LLM, VAE and mmproj companions, queues the uploaded reference, and runs sd-cli
with `--ref-image`, `--prompt`, requested width/height and generation parameters.
Companions use `--llm`, `--vae` and `--llm_vision`; primary weights use
`--diffusion-model` or `--model` according to saved modelType. Reference presets
are auto-detected by sd-cli; no img2img `--init-img` or strength is supplied.
See [upstream editing documentation](https://github.com/leejet/stable-diffusion.cpp/blob/master/docs/edit.md).
Canvas selects source dimensions and saved generation recommendations, retaining
source history and normalizing returned output to source resolution if needed.

Reference-image editing also supplies `--flow-shift 3 --offload-to-cpu --diffusion-fa --model-args qwen_image_zero_cond_t=true`. Fatal/error-level Vulkan `ErrorOutOfDeviceMemory`/`ErrorOutOfHostMemory` output aborts the active generation process; the daemon waits for process termination and returns the command and memory diagnostic as a job error, releasing the queue. Warnings, including pinned-memory allocation failures that fall back to CPU buffers, are not treated as failures.

Image generation and reference-image editing both pass `--offload-to-cpu` to sd-cli.

## Updating a remote Linux installation

Use `scripts/update-nukleus.sh` on the service host as the checkout owner.
It runs `git fetch --prune`, `git pull --ff-only`, CMake configure/build, CTest,
and the existing systemd installer through `sudo -n`. Configure the branch's
upstream first and commit or stash tracked changes. Untracked files are retained;
Git refuses a pull that would overwrite them. Dependencies must already be
installed. `sd-cli` and the other runtime tools are not updated.

```sh
ssh user@service-host '/path/to/nukleus/scripts/update-nukleus.sh'
# Custom build directory and libraries installed elsewhere:
scripts/update-nukleus.sh --build-dir build-release \
  --cmake-arg -DCMAKE_PREFIX_PATH=/opt/boost
```

New build directories use Ninja and Release; existing CMake cache settings remain
in effect. Additional configure arguments use repeated `--cmake-arg ARG` options;
installer options follow `--`. Installation runs only after tests pass. Valid
existing service configuration and model data are preserved by the installer,
and installation restarts the service, interrupting active jobs. No rollback is
performed if installation fails; inspect its error before retrying.

For password-based sudo, allocate a terminal and cache credentials in the same
SSH session before running the updater:

```sh
ssh -t user@service-host 'sudo -v && /path/to/nukleus/scripts/update-nukleus.sh'
```

Unattended runs require suitable passwordless sudo access. Do not run the entire
updater as root. Build/test failures leave the installed service untouched, but
the checkout may already have advanced to the fetched revision.


## Identity portrait packages

The IdentityPackage helper of the frozen Qt SDK packages one to four ordered PNG references, face
and hair prompts, generation/edit usage prompts and seed metadata locally as a version-2 .kiraid ZIP. It contains
manifest.json (type kira-identity, version 2) and reference PNGs only.
Canvas exports it with a native Save dialog and atomic QSaveFile.
LibArchive is a dependency of that SDK only; no identity extraction environment
or service-side extraction subprocess is required.

## Companion model assignments

The Companion category manages named VAE/mmproj entries in models/companion/.
The subtype is stored in recommendedOptions.subtype. MMPROJ requires GGUF.
LLM forms use a None/installed-MMPROJ selector instead of a companion URL.
Install/configure transports mmprojModelId and saves it atomically beside the LLM
metadata, preserving it when omitted and clearing it with an empty string.
Deletion/retyping of an assigned companion is rejected; deleting an LLM never
deletes a shared companion. Tests cover required names, subtype filtering,
assignment persistence, shared-file preservation and empty category panels.
Upscalers have no recommended options or explicit-content classification.

## Issues, CI and releases

Report bugs and propose ideas through the GitHub issue forms; blank issues are
disabled. Keep tokens, LAN addresses, private prompts and model paths out of
reports.

`.github/workflows/ci.yml` runs for every push to `main` and every pull request, in Fedora
containers with the packages of the README: a release build, a build with
AddressSanitizer and UndefinedBehaviorSanitizer, and the frozen Qt SDK with its test.

To release, set `project(Nukleus VERSION …)` in `CMakeLists.txt`, optionally add
`docs/release-notes/<version>.md`, then push a matching `v<version>` tag.
`.github/workflows/release.yml` checks the version, builds and tests the tag, and
attaches `nukleus-<version>.tar.gz`, `get-nukleus.sh` and `SHA256SUMS` to a draft
release that the maintainer publishes. `scripts/get-nukleus.sh` is the
one-command installer served from `releases/latest/download/`;
`nukleus-get-test` checks it against a fake release with stubbed tools.
