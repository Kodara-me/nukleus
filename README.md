# Nukleus

Nukleus is a Linux service that keeps your local AI models and runs image, video and text jobs on them, one at a time in a single FIFO queue, for any number of client applications over the versioned WebSocket protocol v3. Clients pick an installed model by its opaque ID and submit jobs; they never touch the service's files. [Kaimera](https://github.com/Kodara-me/kaimera) and Kira Canvas are example clients.

## Features

- Image generation, reference-image editing and fixed 2× upscaling, run with `sd-cli`.
- Image animation: a start image (and optionally an end image) becomes a short video, with seamless ping-pong loops and MP4 output.
- Text chat and prompt enhancement with llama.cpp models.
- A model catalogue with recommended options, companion files (VAE, text encoders, vision projectors, LoRAs) and installation from HTTPS URLs or local files.
- Presets and editing qualities shared by every client.
- Progress reporting and binary results over the WebSocket, with the same queue for every client.
- A token-protected LAN listener, or loopback only.

## Architecture

- **`nukleusd`** is the daemon. It owns the models, the queue and the WebSocket API on port `9384`.
- **`nukleus-web`** is a small web service, a client of `nukleusd` like any other, for the local network. It listens on port `9385` and serves a responsive page that shows whether Nukleus is available and, when it is not, why, and lets you generate, edit and animate images. See [Web service](#web-service).
- **`nukleusctl`** is the command line that lists, installs and deletes the models of the local service, on Linux and Windows, without a graphical session.
- **`nukleus-manager`** is the graphical administrator tool, a GNOME application for Linux, that installs and configures models and presets, on this computer or over the LAN.

The daemon, the web service and `nukleusctl` are plain C++20 on Boost; the manager is written in C with GTK 4 and libadwaita. None of them uses Qt. `src/sdk/` keeps the former C++/Qt client library, [frozen](#the-frozen-qt-sdk), for the applications that still use it. Any other client uses [the protocol](docs/protocol-v3.md) directly.

## Install

On Linux, one command builds the latest release, runs its tests and installs it
as a systemd service with `nukleusctl` and the manager in `~/.local/bin`:

```sh
curl -fsSL https://github.com/jstmichel/nukleus/releases/latest/download/get-nukleus.sh | sh -s -- -- --install-backend
```

It needs curl, sudo and the [build packages](#build), to be installed first; it
installs none itself. The installer asks where the service listens.
Installer options follow `--`, for example a loopback-only service with a
desktop shortcut:

```sh
curl -fsSL https://github.com/jstmichel/nukleus/releases/latest/download/get-nukleus.sh | sh -s -- -- --install-backend --listen 127.0.0.1 --desktop-shortcut
```

The installer has two component flags, and a host with nothing installed needs at
least one of them (`get-nukleus.sh` stops before downloading otherwise):

- `--install-backend` installs `nukleusd`, `nukleusctl` and the manager;
- `--install-web-service` installs the [web service](#web-service). A web-only host,
  such as a NAS next to the machine that runs `nukleusd`, takes
  `--install-web-service --web-listen ADDRESS --web-backend-host HOST --web-backend-token TOKEN`,
  or asks for each one when run from a terminal.

Every component already installed is updated, with or without a flag, so
`update-nukleus.sh` keeps the host's selection.

`--version v0.1.0` installs a given release and `--dry-run` stops before
installing. The archive is checked against the release's `SHA256SUMS` and
nothing is installed when it does not match or a test fails. Image work also
needs the runtime tools listed under
[Runtime tools on Arch Linux](#runtime-tools-on-arch-linux).

### Windows

On Windows 11, `scripts\install-nukleus.ps1` installs the built daemon and web service as
Windows services (`nukleus` and `nukleus-web`), started with the machine, and the `nukleusctl`
command. The graphical manager runs on Linux only; from there it also manages a Windows host over
the LAN. Build first (see [Build on Windows](#build-on-windows)), then run from an elevated
PowerShell:

```powershell
scripts\install-nukleus.ps1 -InstallBackend -BuildDir build-msvc `
    -LlamaServer 'C:\Program Files\llama.cpp\llama-server.exe'
```

The services run as their own virtual accounts, which cannot read a user's profile: install the
runtime tools (`sd-cli`, llama.cpp's `llama-server` and `llama-completion`, `ffmpeg`)
machine-wide, for example `winget install ggml.llamacpp --scope machine`, and the installer
stores their absolute paths. It stops, naming the tool, when a path is under `C:\Users`, and
warns about a tool it cannot find. Data and logs are under `%ProgramData%\Nukleus`. See
[Deployment](docs/deployment.md#windows) for every option, updates, permissions and removal.

### Web service

`nukleus-web` serves a plain HTML page and a small API to any browser on the local
network, with no sign-in: it answers only loopback, private and link-local source
addresses, and only requests whose `Host` names this machine. It connects to
`nukleusd` on port `9384` and reconnects on its own. It is configured by
environment variables:

| Variable | Meaning |
| --- | --- |
| `NUKLEUS_WEB_LISTEN` | A LAN IPv4 address to listen on, besides `127.0.0.1`. Unset: loopback only. |
| `NUKLEUS_WEB_BACKEND_HOST` | The host of `nukleusd`. Default `127.0.0.1`. |
| `NUKLEUS_WEB_BACKEND_TOKEN_FILE` | A file holding the LAN token, required when the backend host is not loopback and never used for loopback. |

From a build, with `nukleusd` running on the same machine:

```sh
./build/src/nukleus-web
```

Then open `http://127.0.0.1:9385/`. The page shows whether Nukleus is available and,
when it is not, why, and offers four actions, each with the installed models that can
run it, shown by display name. An action no installed model can run, or that Nukleus
does not offer, is shown as unavailable with the reason.

- **Text to image**: image-generation models that can generate. Edit the prompt,
  negative prompt, width, height, steps, CFG scale and seed (prefilled from the
  model's recommended options, else 1024 × 1024, 28 steps, CFG 7, seed -1).
- **Image to image**: the same fields and models, plus one source image and its
  strength (0 to 1, default 0.55).
- **Edit**: image-generation models that can edit. Give an instruction, a source image
  and up to seven reference images; steps, CFG scale and seed are available too. The
  job has the size of the source image. An image with more pixels than the model's
  recommended width × height (1024 × 1024 without one) is scaled down on its own,
  keeping its aspect ratio, with sides that are multiples of 64, so a phone photo edits
  in the time and memory the model was tuned for; smaller images are sent unchanged.
- **Image to video**: animation models with all their files. Give a prompt, a negative
  prompt, a seed, a start image and optionally an end image; every other option is left
  to the model. When Nukleus can make `mp4`, the video is asked in that container so it
  plays in phone browsers.

Images are PNG or JPEG, at most 32 MiB each and 96 MiB for all the images of a job, chosen
from the device's files or, on phones and tablets, its camera or gallery. Every image is
decoded by the web service: one that cannot be read refuses the job with a message naming
it. Jobs wait in a queue of at most 8 in the web service, which sends them to `nukleusd`
one upload at a time; a ninth waiting job is refused as busy.

Each job shows its queue position, then its progress, then the image or video (with playback controls) inline with a
download button, or its error. The jobs of a browser are listed newest first and kept
in that browser across reloads; the web service keeps the 20 most recent jobs and
their results in memory only, so older jobs and every job from before a restart show
as no longer available. The page uses no external resource and works from 360 px wide.

The API behind the page:

- `GET /api/status` answers the connection state (`available`, `unavailable` or
  `connecting`), while unavailable its reason (`unreachable`,
  `authentication-refused` or `incompatible-protocol`), and the actions with their
  models. The model list is read from `nukleusd` on every request.
- `POST /api/jobs` takes a `multipart/form-data` request (`action` is `text-to-image`,
  `image-to-image`, `edit` or `image-to-video`, with `modelId`, `prompt`,
  `negativePrompt`, `width`, `height`, `steps`, `cfgScale`, `seed` and `strength` where
  the action has them, and the image files `image`; `source` and `reference` (up to 7);
  or `startImage` and `endImage`) and answers the job's identifier, a random 128-bit
  value. It answers `400` with a message for an image it refuses, `413` for an image over
  32 MiB or images over 96 MiB, and `503` while two other requests are sending a body or
  8 jobs already wait to be sent.
- `GET /api/jobs/<id>` answers the state (`queued`, `running`, `finished` or
  `failed`), queue position, progress and error, and `GET /api/jobs/<id>/result` the
  image with its MIME type, for download. A job that is not held anymore answers `404`.
  No request lists jobs.

### Runtime tools on Fedora

llama.cpp is packaged, with ROCm for AMD graphics cards. `sd-cli` is built from source, here
with Vulkan:

```sh
sudo dnf install llama-cpp glslc glslang spirv-headers-devel vulkan-headers vulkan-loader-devel openssl-devel
git clone https://github.com/leejet/stable-diffusion.cpp.git
cd stable-diffusion.cpp
git checkout 9e7eed7
git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSD_VULKAN=ON -DSD_SERVER_BUILD_FRONTEND=OFF
cmake --build build --target sd-cli
sudo install -m 0755 build/bin/sd-cli /usr/local/bin/sd-cli
sudo systemctl restart nukleus
```

Commit `9e7eed7` (2026-11-22) is the last version of `sd-cli` that Nukleus supports. The next one
removed the high-noise options that animations need, and changed the messages that image
progress is read from.

### Runtime tools on Arch Linux

The daemon runs `sd-cli` for image jobs and llama.cpp's `llama-server` or
`llama-completion` for text jobs. On Arch Linux and derivatives such as
CachyOS, build both with the Vulkan backend from the AUR:

```sh
paru -S llama.cpp-vulkan-git stable-diffusion.cpp-vulkan-git
```

The stable-diffusion.cpp package builds the latest sources: build the commit given
[above](#runtime-tools-on-fedora) instead until Nukleus supports them.

`ffmpeg` is optional: it makes the ping-pong loops and the MP4 output of
`image.animate` (`sudo pacman -S ffmpeg`). The service uses the `ffmpeg` on its PATH, or the one
`NUKLEUS_FFMPEG` names in `/etc/nukleus/nukleus.conf`. In the same way `NUKLEUS_SD_CLI` names the
`sd-cli` to run when it is not on the service's PATH; unset or empty, the `sd-cli` on PATH is used.

`NUKLEUS_LORA_TRAINER` is optional too: it names a kohya-ss/sd-scripts directory, with its Python
environment in `venv`, that makes the `lora.train` operation (LoRA training) available. Nukleus does
not install it; [LoRA training](docs/lora-training.md) gives the pinned steps for Linux with ROCm,
including where the trainer must live for the service to see it, and the restart the service needs
after the trainer is installed or changed.

`NUKLEUS_LOG_FILE` makes `nukleusd` and `nukleus-web` append their messages to a file instead of the
console, on every platform. Each line starts with an ISO timestamp and the level (`INFO`, `WARN`,
`ERROR`). When the file passes 10 MiB it is renamed to the same name with a `.1` suffix, replacing an
earlier one, and a new file is started. The directory is created when it is missing; unset or empty,
the messages keep their current streams.

Both packages build from the upstream sources and install into `/usr/bin`,
which is on the systemd unit's `PATH`. stable-diffusion.cpp links its own ggml,
so the packages do not conflict. Restart the service after installing or
updating them, then check that the journal no longer reports a missing
`sd-cli`:

```sh
sudo systemctl restart nukleus
journalctl -u nukleus -n 20
```

The unit sets `ProtectHome=true`, so the service cannot run executables from a
home directory: install manually built tools outside `/home` (for example
`/usr/local/bin`) or point `NUKLEUS_LLAMA_SERVER`/`NUKLEUS_LLAMA_COMPLETION` at such a
path. Manual Vulkan builds of llama.cpp also need the `spirv-headers` package.

## First steps

The installer starts the service. Check that it runs, then add a first model with
`nukleusctl` and list it. This example installs an upscaler; replace the URL with
the model file you want (the service downloads it and one installation runs at a
time):

```sh
systemctl status nukleus
nukleusctl add https://huggingface.co/owner/repo/resolve/main/model.gguf --category upscaler --display-name "Upscaler"
nukleusctl list
```

**Nukleus Manager**, in the application menu, does the same in a window, with the
model options. Both connect to the local service without a token. See
[Manager](docs/manager.md) for the window and every command, and
[Models](docs/models.md) for the categories, companions and installation sources.

## Writing a client

A client opens a WebSocket to the service (`ws://127.0.0.1:9384` on the same
machine), authenticates, then asks for the installed models:

```json
{"type":"authenticate","version":3,"token":""}
{"type":"models.list"}
```

Loopback clients may send an empty token; other clients send the configured LAN
token. The service answers `authenticated`, `capabilities` and then
`models.list.result`:

```json
{"type":"models.list.result","categories":[{"category":"upscaler","models":[{"id":"upscaler:model.gguf","name":"model.gguf","fileName":"model.gguf","bytes":67108864,"displayName":"Upscaler","companionFiles":{},"modelType":"checkpoint"}]}]}
```

Jobs then name a model `id` from that list. The complete message reference is in
[Protocol v3](docs/protocol-v3.md).

### The frozen Qt SDK

`src/sdk/` holds the C++/Qt client library of version 0.6.0 (`Nukleus::SDK`). It is
kept as it is for the applications that still use it, gets no new feature and will be
removed once they have left Qt; new clients use the protocol. It is the only part that
needs Qt (6.5+, Network and WebSockets) and LibArchive, and it is not built by default.
An application adds `src/sdk` to its own build with `add_subdirectory`, or installs the
SDK from a build configured with `-DNUKLEUS_BUILD_QT_SDK=ON`
(`cmake --install build --prefix "$HOME/.local"`), then in `CMakeLists.txt`:

```cmake
find_package(NukleusSdk CONFIG REQUIRED)
target_link_libraries(my-client PRIVATE Nukleus::SDK)
```

A minimal client that connects and lists the models:

```cpp
#include <nukleus/ServiceClient.h>

#include <QCoreApplication>
#include <QDebug>
#include <QUrl>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    Nukleus::ServiceClient client;
    QObject::connect(&client, &Nukleus::ServiceClient::modelsChanged, &app, [&client, &app] {
        for (const Nukleus::ModelInfo &model : client.models())
            qInfo() << model.id << model.displayLabel();
        app.quit();
    });
    client.setConfiguration(QUrl(QStringLiteral("ws://127.0.0.1:9384")), {});
    client.connectToService();
    return app.exec();
}
```

The SDK authenticates and requests the models by itself once connected. It also
submits generation, editing, upscaling, animation, chat and prompt-enhancement
jobs and reports their progress and binary results.

## Build

Building from source needs CMake 3.24+, Ninja, C and C++20 compilers, Boost 1.86+,
nlohmann-json, libcurl, libpng and libjpeg, and for the manager GTK 4, libadwaita 1.9+,
libsoup 3, json-glib and libsecret. On Fedora:

```sh
sudo dnf install git cmake ninja-build gcc gcc-c++ boost-devel json-devel \
    libcurl-devel libpng-devel libjpeg-turbo-devel \
    libadwaita-devel libsoup3-devel json-glib-devel libsecret-devel \
    xorg-x11-server-Xvfb util-linux-script
```

On Arch Linux and its derivatives:

```sh
sudo pacman -S --needed base-devel git cmake ninja boost nlohmann-json curl libpng \
    libjpeg-turbo libadwaita libsoup3 json-glib libsecret xorg-server-xvfb
```

The last packages are for the tests only: the window of the manager is tested on a
virtual display, and that test is left out, with a warning, without `xvfb-run`. Then:

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

`cmake --install build --prefix "$HOME/.local"` installs the daemon and the web service
under `libexec/nukleus/`, and `nukleusctl` and the manager under `bin/`. Use
`scripts/install-nukleus.sh` for the complete systemd installation.
`-DNUKLEUS_BUILD_MANAGER=OFF` leaves the manager and its GNOME libraries out. The source
layout and the tests are described in [CONTRIBUTING.md](CONTRIBUTING.md).

### Build on Windows

Building on Windows needs Visual Studio 2022 Build Tools, CMake, Ninja and vcpkg, which builds
the libraries listed in `vcpkg.json` during the first configuration. From a Visual Studio
developer prompt:

```bat
cmake -S . -B build-msvc -G Ninja -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build-msvc
ctest --test-dir build-msvc
```

The tests that need a POSIX shell are not registered on Windows; the installer test runs the
PowerShell scripts with `-DryRun`.

## Documentation

- [Protocol v3](docs/protocol-v3.md): the WebSocket protocol reference.
- [Manager](docs/manager.md): the graphical manager and the `nukleusctl` command line.
- [Models](docs/models.md): categories, recommended options, image, animation and companion models, installation sources, storage layout.
- [Jobs](docs/jobs.md): image generation and editing, upscaling, prompt enhancement, text chat, image animation.
- [Presets and routing](docs/presets.md): generation presets, editing qualities and `model-routing.json`.
- [Identity portrait packages](docs/identity-packages.md): the SDK `.kiraid` helper.
- [Deployment](docs/deployment.md): the systemd installer, split storage, remote updates and migrations.
- [CONTRIBUTING.md](CONTRIBUTING.md): building, testing and contributing.

## Upgrading from Kira Service

Nukleus was previously named Kira Service. The installer migrates such a
deployment in place (service, account and group, configuration and data), the
daemon and the manager migrate their own data and settings, and clients built
against the SDK switch to the `NukleusSdk` package names. The protocol and port
`9384` are unchanged. See
[Upgrading from Kira Service](docs/deployment.md#upgrading-from-kira-service)
for the details.

## License

Nukleus is released under the [MIT License](LICENSE).
