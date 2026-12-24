# Nukleus Development Contract

## Reviewable and reversible edits

- Use the `apply_patch` tool for all manual text-file additions, edits, and deletions. Do not use Python, Perl, sed, shell redirection, or other scripts to rewrite project files.
- Project generators and formatters may update files when required by the task. Identify these tool-generated changes and review their diffs.
- Inspect Git status before editing, preserve pre-existing user changes, and keep edits uncommitted unless the user requests a commit. Review the final diff, run `git diff --check`, and report changed files, including new untracked files.
- Keep changes small so they can be reviewed and undone independently. When asked to undo work, revert only the agent's changes while preserving subsequent user edits; never use a broad reset or discard unrelated changes.

## Development rules

- Nukleus is a C++20 backend on Boost, with a graphical manager in C on GTK 4 and libadwaita. Nothing outside `src/sdk/` uses Qt; add no Qt or KDE dependency. Keep the daemon, the web service, `nukleusctl` and the manager separate executables.
- `src/sdk/` is the Qt SDK of version 0.6.0, frozen until Kaimera leaves Qt. Do not change it, link it from another program or port new features to it. It is built only with `NUKLEUS_BUILD_QT_SDK=ON` or by an application that adds the directory, and must keep configuring on its own.
- The daemon owns model storage, a single active HTTPS model installation, recommended model options, temporary jobs, and a FIFO execution queue for `sd-cli` image jobs. It never exposes service paths over WebSocket.
- `nukleusctl` holds the `list`/`add`/`attach`/`delete` commands, on Linux and Windows, local at `127.0.0.1:9384` and without a key. `nukleus-manager` is the window only, on Linux; it accepts and ignores `--gui` and points any command to `nukleusctl`. Both are installed into the invoking user's `~/.local/bin`, the manager with a user-owned application-menu entry, hicolor icons referenced by absolute path and an opt-in (`--desktop-shortcut`) desktop shortcut; uninstall removes them. The entry's `StartupWMClass` is the application identifier, `me.kodara.NukleusManager`.
- The manager uses the last authenticated host, loopback without a key by default. Its connection dialog accepts IPv4 or localhost and a masked key, and makes a ws:// address on fixed port 9384. It opens by itself only when the service refuses the key; an unreachable service shows a banner while the manager retries. Persist only after authentication; failure retains the draft and Cancel preserves the saved connection. LAN connections require a configured listener/token and a trusted network. Browse remains a local-only import workflow.
- The LAN key of the manager lives in the session's keyring (libsecret) only. Never write it to a file or a log; without an unlocked keyring, ask for it in each session. A key found in a settings file of 0.6.0 or of Kira Service moves to the keyring after the first successful authentication, and only then leaves the file. Tests use an in-memory store and never the real keyring.
- Sources are organized under `src/protocol/`, `src/service/`, `src/daemon/`, `src/client/`, `src/cli/`, `src/web/`, `src/manager/` and `src/sdk/`; every executable is built in `build/src/`, where the installers look for it.
- The daemon and the web service run one `io_context` on one thread. Do not block it: slow work is asynchronous or in a child process.
- `tests/protocol/` holds what a client observed from version 0.6.0. A difference is a change of protocol v3; never edit a record to make a test pass.
- The daemon always listens on `127.0.0.1`; a configured LAN IPv4 address adds a second listener on the same port. Loopback authentication is tokenless; LAN authentication remains token-protected.
- Preserve protocol v3 unless an explicit compatibility slice changes it. Canvas and other clients select opaque model IDs and submit work; Canvas may expose installation only for explicitly curated packages through the SDK, while the local manager remains the general model-management UI.
- CMake installs the daemon and the web service to `libexec/nukleus/`, and `nukleusctl` and the manager to `bin/` under the selected prefix; the shell installer remains authoritative for systemd deployment and configuration.
- The Linux installation must work with SELinux enforcing and storage under `/srv`, without a policy module: the service runs in `unconfined_service_t`, and the installer restores the labels of what it installs.
- Use `$XDG_DATA_HOME/nukleus/models/` with `upscale/`, `llm/`, `companion/` and `animation/` subdirectories. Generation models in the root also serve image.edit with reference-image conditioning. Never overwrite installed model files. Keep the legacy-root migration safe and non-merging.
- `--models-dir`/`--config-dir` (always together) select the split layout: weights in `models-dir/{generation,upscale,llm,companion,animation}/` and the catalogue (`<category>.json` in the former metadata.json format, plus `model-routing.json`) in `config-dir/catalog/`. The weight tree may be shared with other applications and is never named after this service. `scripts/migrate-nukleus-storage.sh` copies a legacy tree into it without modifying the source or merging into non-empty destinations.
- Linux systemd deployment keeps the `nukleus` account, `/etc/nukleus`, `/var/lib/nukleus`, `/run/nukleus`, and fixed port `9384`. Installer `--models-dir`/`--config-dir` store `NUKLEUS_MODELS_DIR`/`NUKLEUS_CONFIG_DIR` in nukleus.conf, preserved by updates, and render `RequiresMountsFor=` and `ReadWritePaths=` for the weight tree and catalogue only. A storage tree with a non-root group is shared: the service joins that group and directories receive setgid group write without recursive chown. Groups are resolved by numeric id: a storage directory whose group id has no name stops the installer before any change, the legacy migration included, with the path, the id and both fixes (`chgrp` to a named group or `groupadd -g`); never pass a placeholder or numeric id as a group name. The token remains in `/etc/nukleus`.
- Windows runs the daemon, the web service and `nukleusctl`, not the manager. Windows deployment: `scripts/install-nukleus.ps1` and `scripts/uninstall-nukleus.ps1` (elevated PowerShell, `-DryRun` supported) register `nukleusd` as the service `nukleus` and `nukleus-web` as `nukleus-web`, each with automatic start, a virtual account (`NT SERVICE\nukleus`, `NT SERVICE\nukleus-web`) and restart after 5 seconds, from `%ProgramFiles%\Nukleus`, with data under `%ProgramData%\Nukleus` (`config\`, `models\`, `web\`, `logs\`, `tmp\`) and the split storage layout always used. The installer is the only writer of the service command line and `Environment` value, stores absolute runtime-tool paths and refuses any under a user profile, adds a Private-profile firewall rule only for a LAN listener, and keeps listen addresses, tokens, storage and tool paths on updates. The uninstaller keeps `%ProgramData%\Nukleus` and given storage directories unless `-Purge` is confirmed, and never removes a directory outside it. `tests/NukleusWindowsInstallerTest.ps1` runs both with `-DryRun`.
- Nukleus was formerly Kira Service. Keep the rename migrations move-only and non-merging: the installer renames the `kira-service` account/group in place and moves `/etc/kira-service`, `/var/lib/kira-service` and `data/kira-service`, rewriting `KIRA_SERVICE_*` keys; the daemon renames `$XDG_DATA_HOME/kira-service`; the manager reads legacy `Kira Service Manager` settings only when it has none of its own. Refuse when both old and new locations exist.
- Shared VAE and LLM text encoders are assigned by opaque IDs; LLM MMPROJ uses a shared companion ID. Never copy/delete shared weights with a primary model. Keep legacy companionUrl, companionFileName, companionUrls/companionFiles and string metadata compatible without restoring removed CLIP/image-level mmproj controls or execution arguments. Legacy VAE/LLM attachments remain fallbacks. Existing attachment operations never redownload or overwrite the primary. Stage files and publish metadata atomically; cancellation/failure preserves an existing primary and recommendations. Do not perform SHA-256 download checks. Diffusion models use --diffusion-model and checkpoints use --model. Validate generation values/types before queuing, omit automatic sampler/scheduler flags, and preserve numeric precision. Never auto-apply numeric recommendedOptions to jobs, except for image.animate (below).
- Build and run CTest after each slice. Keep README and CONTRIBUTING accurate.
- Missing image-generation dimensions/steps use GenerationRequest defaults (1024×1024, 28), while supplied invalid values remain errors. Keep absent CFG at 7 and automatic backend choices omitted. An external VAE remains optional for complete checkpoints; never substitute numeric defaults for missing model weights.

## Manager UI and recommended options

Generation models serve image.generate and/or image.edit according to saved
recommendedOptions.canGenerate/canEdit (missing flags default true). At least one
must be true. canEdit also means the model uses reference images (sd-cli `-r`): the
Manager labels it "Can Edit (uses reference images)" and image.generate rejects
`inputCount` for a model without it. Both operations resolve original generation
IDs, model types and companions from the generation directory. Existing legacy
directories and metadata remain on disk, without migration or deletion.

A nonblank displayName (trimmed, 1–256 characters) is mandatory for every new
installation and save. Empty renames are rejected; omission preserves an existing
name. Manager add/save buttons require a name. CLI add requires --display-name.
Names are labels only; keep opaque IDs and never rename existing weight files.
Category/subtype selections leave the right configuration panel empty.
Primary filename collisions receive a numeric suffix before the extension;
never overwrite weights and keep companions scoped to the final primary name.

- Prompt enhancement executes installed LLM (llm-chat) models through the shared
  FIFO on the loopback llama-server (text.chat's `LlamaServerRunner`, with
  text.chat's default load settings so a chat client using them shares the
  loaded model; another model or setting restarts it), falling back to a
  llama-completion subprocess without llama-server, using saved temperature/topP/contextLength/
  maxTokens recommendations or shared LLM defaults. Per-job overrides accept these
  fields, a string systemPrompt up to 64 KiB and a boolean penalizeRepeats (default
  true; false disables the prompt-wide repetition penalty for faithful rewrites),
  without changing model metadata. Pass no top-k, min-p or sampler order, so the
  GGUF's general.sampling recommendations or llama.cpp's defaults apply.
  Unknown/invalid fields fail before queueing. Empty text requests a new description.
  Send the systemPrompt instructions at the start of the
  single user message, never through `--system-prompt-file`: llama-completion
  formats a system prompt alone, and templates requiring a user query (Qwen3.5
  and similar) abort on it.
  Preserve timeout/output limits, error recovery and disconnect cancellation.

- text.chat is a generic multi-turn chat: clients send system/user/assistant
  messages and receive one complete reply (never streamed). Keep it free of any
  client-domain logic. Chat-only overrides (stop, topK, minP, repeatPenalty,
  seed, engine, gpuLayers, kvCacheLocation, kvCacheType, flashAttention,
  jsonSchema, reasoning, DRY/XTC values, chatTemplate) never change model
  metadata, prompt.enhance or image jobs. A jsonSchema is client-owned: pass it
  to llama.cpp, verify the reply parses and return it decoded, but never
  interpret its fields. Accept only chatTemplate names listed by the engine's
  `--help`; llama.cpp treats any other string as a literal Jinja template. The default `server`
  engine is a loopback llama-server owned by `LlamaServerRunner` (random port,
  private API-key file, PDEATHSIG); a changed model or load setting restarts it.
  Unload it before every other job (prompt.enhance on it excepted) and after the
  idle period, so it never competes with sd-cli or llama-completion for GPU memory. `gpuLayers` other
  than `auto` passes `--fit off`: a model that does not fit must fail, not spill
  onto the CPU. text.chat.load and text.chat.unload are FIFO jobs: load takes
  text.chat's model and parameters without messages and keeps the first-chat
  lazy load; unload relies on the rule that every job not using llama-server
  stops it. Tests use the fake server and must never start a real one.

- The manager uses the plain libadwaita theme and widgets, with no custom colors: an
  AdwNavigationSplitView with the models on the side and the options of the selected
  one beside it, AdwDialog for forms and AdwAlertDialog for confirmations. It works
  down to 360 pixels wide, in light and dark style, and with the keyboard alone.
- Manager code is C17 in GObject style: g_autoptr ownership, asynchronous calls with
  a GCancellable, no blocking call on the main loop. It speaks the protocol itself;
  the C option rules must agree with src/protocol (nukleus-manager-rules-test).
- Reuse one options form for installed model editing and the add/download modal.
  Confirm unsaved edits; wait for service acknowledgment before reporting Save.
- Install one model (and optional companion) at a time globally. Refuse concurrent
  requests with model-install-busy; keep the image execution FIFO unchanged.
  Closing the download modal cancels its owned install; success closes only after
  all requested files and metadata are saved. Errors preserve entered fields for retry.
- Protocol v3 adds optional recommendedOptions, models.configure, and owned
  models.install.cancel. Keep old client calls and enum states source-compatible.
  Options are recommendations only; do not silently change execution arguments
  (image.animate is the one exception, below).
- ModelOptions in the Protocol target owns category defaults and validation.
  Image generation use square resolution, steps, CFG, sampler, scheduler,
  capability flags, shared VAE/text encoder IDs and an optional promptFormat
  (natural, phrases or tags; default and fallback phrases, set manually in Manager,
  never inferred and never applied to execution; SDK ModelInfo::promptFormat());
  LLM uses temperature/top-p/context/max tokens
  and canBeTextEncoder (default false). LLM "Default prompt enhancer", "Default prompt
  translator" and "Default image describer" checkboxes save exclusive
  defaultPromptEnhancer/defaultPromptTranslator/defaultImageDescriber booleans (default
  false): at most one LLM per role, the same LLM may hold several, and saving a role
  clears it on other LLMs atomically. Configure broadcasts `models.changed` to other
  clients; the SDK exposes defaultPromptEnhancerModelId()/defaultPromptTranslatorModelId()/
  defaultImageDescriberModelId(). No job consumes the roles: clients choose the model.
  An LLM with an assigned MMPROJ companion loads with it (`--mmproj`) on llama-server
  for every text.chat and prompt.enhance, and text.chat accepts 1–8 PNG/JPEG images
  (imageCount, uploaded like edit inputs) shown before the last user message's text;
  the SDK sends TextChatRequest::images when canChatWithImages(). Clip Skip has no configuration control. Upscalers have no
  recommended options or explicit-content control. Companion models expose only
  their VAE/mmproj/T5-XXL subtype; hide unrelated fields and recommendations hints.
- Preserve legacy metadata.json companion strings and untouched entries when
  adding object entries. Write atomically (temporary file, then rename); reject mutation on
  unreadable metadata. Keep existing models without recommendations usable.
- Embed the manager PNG icon exports in the program. Keep generated master
  artwork and provenance under assets/icons; do not add runtime asset conversion.
- Keep documentation in English. UI tests use isolated settings and disposable
  local service fixtures; never mutate live installed models to exercise tests.

- Image-generation and LLM models expose a top-level `explicitContent` boolean, default false.
  The Manager's shared add/edit form owns its checkbox. Install/configure accept
  an optional boolean; omission preserves existing classification. Store it atomically
  with recommendations in category-local metadata, preserving legacy and companion
  fields. Return it in lists and install/configure completion. Keep protocol v3;
  consumer catalogue filtering is local and does not alter execution permissions.

Image-generation forms select installed Companion/VAE and eligible LLM entries
through recommendedOptions.vaeModelId/textEncoderModelId, with None. These shared
references are validated and protected against deletion/reclassification, including
pending installs; image model deletion never deletes shared weights. Execution
uses --vae/--llm and the selected LLM's mmprojModelId as --llm_vision. CLIP-L,
CLIP-G and image-level mmproj controls/arguments are removed. Legacy attachment
APIs/CLI and files remain compatible; VAE/LLM files serve as fallbacks when no
shared assignment exists. Optional files retains legacy VAE removal/replacement.
LLM models select a separately installed MMPROJ companion by opaque ID; no LLM
mmproj URL is accepted. Editing jobs use image.edit with uploaded reference-image bytes.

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

Sampling progress reports the step being sampled: sd-cli prints completed steps, so
currentStep is completed + 1 (capped at totalSteps; "sampling using" starts at 1) while
the percentage follows completed steps. sd-cli redraws its bar as "\r ... n/N - ..."
without a line end until the last step, so the runner also reads a complete "n/N -"
counter from unterminated output instead of waiting for the next redraw; repeated
counters are not re-emitted and the running step never moves backwards.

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
Temporary testing override: the shared image generation runner passes
`--diffusion-fa` exactly once for generation and editing, together with
`--vae-conv-direct` to keep VAE decoding within the Vulkan pinned-memory limit.
Per-model configuration is deferred; do not add Manager controls in this slice.

Linux remote updates use `scripts/update-nukleus.sh` as the checkout owner:
fetch and fast-forward the configured upstream, configure/build/test, then invoke
the existing systemd installer with `sudo -n`. Keep installation gated on passing
tests and retain existing installer configuration/model-preservation behavior.
The runtime tools (sd-cli, llama.cpp, ffmpeg) are not updated by this script.


## Service-owned presets

Manager Presets… lists the presets under fixed Generation and Editing groups.
Generation starts with Photorealism / Photoréalisme and Illustration. Add preset
and Remove preset add a preset (generated unique
`preset-…` ID, default bilingual names, unassigned, one identity portrait, empty
prefixes) or remove the selected preset;
Generation keeps 1–16 presets. Preset IDs are never edited. Presets have no
quality layer: each carries exactly one ModelAssignment (modelId plus optional
Steps/CFG snapshot). Editing has the fixed qualities Fast / Rapide (`edit-low`),
Balanced / Équilibré (`edit-medium`) and Quality / Qualité (`edit-high`), each
with its own ModelAssignment; exactly one is the default (Balanced initially),
which clients preselect and use when they edit without a quality choice.
Qualities cannot be added, removed or renamed. Drag/drop and reparenting are
not permitted. Preset selection edits English/French names, Model, Steps, CFG
and optional positive/negative prefixes; editing quality selection edits Model,
Steps, CFG, optional positive/negative prefixes and a "Default quality" checkbox (checking it moves the default; the
default cannot be unchecked). Choosing a model snapshots its
recommendations, or shared defaults when absent. Save persists those values
including manual edits; catalogue refresh must not replace them. Unassigned
clears the assignment and snapshot.
Keep only Save/Cancel buttons; await acknowledgment and discard drafts on Cancel.

Store version-6 model-routing.json beside model metadata, written atomically:
presets carry modelId/steps/cfgScale and the top-level `editingQualities` array
carries each quality's id/name/nameFr/modelId/steps/cfgScale, boolean `default`
and positivePrefix/negativePrefix strings (optional on read, empty when absent;
at most 65536 characters).
Versions 4 and 5 stored one `editing` assignment, copied into every quality.
Each preset carries `identityViews` (1, 2 or 4; default 1): the number of
sequential identity portraits clients request with it. The service does not use
it for generation. Manager edits it as "Identity portraits" on the preset page
(hidden for editing qualities). Versions 1–4 load with 1.
Preset prompt flows are removed: presets hold no LLM steps, reads ignore a
`promptFlow` stored by earlier documents (versions 3–6) and Save no longer writes
it. LLM roles live only in the exclusive defaultPromptEnhancer/
defaultPromptTranslator/defaultImageDescriber LLM options; clients run them through
prompt.enhance or text.chat.
Transmit name (English) and nameFr for every preset and quality. SDK displayLabel
uses French for French locales, English otherwise. Validate 1–16 presets
with unique nonblank IDs (at most 64 characters) and nonblank English/French
names (at most 256 characters), the fixed editing qualities with exactly one
default, plus numeric bounds (Steps 1–200, finite CFG 0–100).
Versions 1–3 stored Fast/Balanced/Quality tiers: reads keep only each preset's
Fast (`photo-low`, `illustration-low`) tier as its assignment and drop the other
preset tiers, but keep all three editing tiers; a permanent editing tier becomes
the default (Balanced otherwise). Version-1 reads project
known preset IDs onto the fixed structure, retaining known prefixes. Missing
parameters are initialized from model recommendations.
Do not write during reads; Save writes version 6 and retires legacy entries.
Reject malformed/unreadable storage without overwriting. Block mapped-model
deletion and disabling required capabilities, including companion installs.
External disappearance leaves assignments intact.
Manager displays preset names in English explicitly.

Additive protocol-v3 model-routing.get/configure return .completed with routing;
broadcast model-routing.changed on Save and advertise model-routing capability.
Generation routing requires only presetId and rejects `qualityId`. image.edit is
routed by an optional `qualityId`: the service resolves the quality's model,
rejects a conflicting modelId, presetId or styleId, and fills omitted Steps/CFG
from its snapshot. After validating the original instruction, it composes the
quality's positive/negative prefixes first (comma-separated) onto the prompt and
negative prompt sent to sd-cli; prefixes never pass through an LLM
and are never returned to clients; an unknown or unassigned quality fails with
model-routing-unavailable. Edits without qualityId keep direct-model behavior.
Resolve the model on the service and reject conflicting modelId or mixed styleId.
Validate the original prompt, compose generation prefixes once, and snapshot before
upload/queueing. Omitted job Steps/CFG use the preset's snapshot; explicit valid
job values take precedence. Direct-model requests retain their prior behavior.
A routed generation never runs an LLM; its result returns the submitted
(trimmed) prompts without preset prefixes. There is no `prompt-flow.run`
operation or `skipPromptFlow` option; an unknown option is rejected.
Editing adds only its quality's prefixes, never preset prefixes. Preserve legacy style APIs/metadata for old clients,
without Manager UI. Canvas consumes this configuration; deploy service first.

## Identity package contract

The IdentityPackage helper of the frozen Qt SDK stores a compressed version-2 .kiraid ZIP:
manifest.json (type kira-identity, version 2), reference.png and optional ordered
reference-2.png through reference-4.png. Store face/hair descriptions, seed
metadata and generationPrompt/editPrompt instructions for using the references. Canvas generates portraits normally, then packages them locally through
LibArchive and QSaveFile. There is no binary extraction or conditioning payload.
Reject malformed, duplicate, oversized or unexpected archive entries.
Removed conditioning/extraction APIs and model categories must not be restored.
Existing user model directories and packages are retained on disk.

Companion is a dedicated model category with recommendedOptions.subtype equal to
vae, mmproj, t5xxl, controlnet or lora. VAE accepts safetensors/ckpt/GGUF; MMPROJ requires GGUF;
T5-XXL (animation text encoder), ControlNet and LoRA accept GGUF/safetensors. A lora base
name (file name without its last extension) cannot contain <, >, : or |, and no other
companion may share it, ignoring case. Standalone
companions have required names and no explicit-content classification.
LLM install/configure accepts optional string mmprojModelId: omission preserves,
empty clears, and nonempty must reference an installed mmproj subtype. Save this
ID atomically in LLM metadata; list it through the SDK. Never copy or delete the
referenced weight as part of an LLM operation. Reject deleting or retyping an
assigned companion and protect references during pending installation.
The Manager add/edit LLM selector offers None and installed MMPROJ entries by ID,
preserving drafts during catalogue refreshes. Text prompt enhancement remains
text-only; this assignment does not introduce image chat.

## Animation models

Animation (`animation`) is the image-to-video category: weights in `animation/`,
catalogue in `animation/metadata.json` or split `catalog/animation.json`. The
primary is the low-noise diffusion model (GGUF/safetensors, modelType always
`diffusion`). Optional per-model attachments reuse companionUrls/companionFiles:
`high-noise` under `companions/<primary>/high-noise/`, `lora-low-noise` and
`lora-high-noise` both under `companions/<primary>/lora/` (one --lora-model-dir).
recommendedOptions holds exactly the required `vaeModelId` (vae companion) and
`textEncoderModelId` (t5xxl companion); validate them on install, completion and
configure. Lists and completions return `missingFiles` (primary, high-noise,
lora-low-noise, lora-high-noise, vae, text-encoder) instead of hiding a model
with an absent file; a role whose file is missing may be attached again.
Shared companions are never deleted with the model; assigned ones (installed or
pending) cannot be deleted or retyped. Display name and explicitContent follow
image-generation rules. No job uses the category yet (image.animate comes
separately).

The Manager's Animation branch lists each model's attached files and shared
VAE/text encoder, marking those in missingFiles. Its add form takes the
diffusion model, optional high-noise model and LoRAs (URL or Browse), and selects
the VAE and T5-XXL companions among installed ones or "New from URL or file":
new companions install first through the ordinary companion installation (named
after their file), then the model with their IDs, in sequence through the single
install slot. Closing the form cancels the running installation; installed
companions stay. Optional files attach/remove high-noise and LoRA roles and
re-attach missing ones. CLI add/attach accept --high-noise, --lora-low-noise,
--lora-high-noise, --vae-model and --text-encoder-model (both IDs required for
add; one on attach keeps the other). The CLI lives in src/cli/ModelCommands.cpp
so its test runs it against a daemon of its own.

image.animate runs `sd-cli -M vid_gen` on an installed animation model through
the shared FIFO, unloading llama-server first. Its option table lives in the
Protocol target (`animationOptions()`), shared by request validation and model
defaults: request-only fields (modelId, prompt, negativePrompt, seed,
hasEndImage) sit in `options`, every sd-cli option in `options.parameters`.
Unknown keys, wrong types and out-of-range values fail with invalid-request
before any upload; free-form values are at most 256 bytes of
`[A-Za-z0-9_.,=:&+-]` so none names a file or host, and names listed by sd-cli's
`--help` (samplers, schedulers, prediction, weight types, sigma presets) are
checked against it, read once. Each option resolves from the request, then the
model's recommendedOptions, then is omitted so sd-cli's default applies; only
container (webm) and seed (-1) have service defaults. This is the one exception
to never applying recommendations to jobs. Animation models accept any subset of
the table beside vaeModelId/textEncoderModelId. Prompts with `<lora:` are
rejected; the service appends the model's LoRA tags per stage (`<lora:NAME:W>`,
`<lora:|high_noise|NAME:W>`, weight from loraWeights, else the model's, else 1;
0 leaves it out). A model with missingFiles fails with model-files-missing.
Uploads are PNG/JPEG: `start` (index 0), then `end` (index 1) with hasEndImage.
SdCliProgressParser's video mode counts both sampling passes as one running
step and ignores counters before `generate_video` and after sampling. Results
carry mimeType, frames (from sd-cli's `generate_video WxHxT` line) and fps,
then the video bytes; failures return the command and stderr tail. pingPong
true and container mp4 fail with backend-not-ready without ffmpeg (ffmpeg, optional,
via NUKLEUS_FFMPEG; capabilities image.animate.pingPong and image.animate.mp4). mp4: sd-cli
writes AVI, one ffmpeg pass encodes H.264/yuv420p/+faststart (with the loop when pingPong).
The file sd-cli wrote must have the signature of the container asked (webm/avi/webp), else
generation-failed naming both. compressionQuality also drives every ffmpeg encode (WebP,
MJPEG, H.264, VP9), 90 when absent.
Tests use the fake sd-cli script and never run the real one.
