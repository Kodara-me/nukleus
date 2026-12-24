# Manager

`nukleusd` is the daemon. Two tools administer it: **Nukleus Manager**
(`nukleus-manager`), a graphical application for GNOME on Linux, and `nukleusctl`, a
command line for the local service on Linux and Windows. Models and their options are
described in [Models](models.md); presets are in [Presets](presets.md).

## Nukleus Manager

The application menu or `nukleus-manager` opens the window: the installed models by
category on the left, companions by kind, and the page of the selected model on the right. A narrow window,
down to 360 pixels wide, shows one at a time. The window follows the light or dark
style of the desktop and remembers its size.

Edit the recommended options of a model on its page, then **Save** to store them on the
service. The page also holds **Explicit content (NSFW)**, off by default, which the
service returns with the model listings. Leaving a model with unsaved changes, or closing
the window, asks whether to save them, discard them or stay.

| Shortcut | Action |
| --- | --- |
| `Ctrl+S` | Save the selected model |
| `Ctrl+N` | Add a model |
| `Ctrl+W` | Close the window |

### Connection

The manager connects at startup to its last service, `127.0.0.1:9384` at first. When that
service cannot be reached, a banner says so, the manager keeps retrying on its own, and
**Connection…** chooses another one. When the service refuses the key, the connection
dialog opens by itself.

Enter the service's IPv4 address, or `localhost`, and its key; the port is always `9384`.
The connection is remembered once the service accepts it; a failed attempt and Cancel
change nothing. A service on this computer needs no key. A remote one needs a LAN listener
and a token, on a trusted LAN or VPN.

The key is stored in the keyring of the session only (GNOME Keyring, through libsecret).
A key that version 0.6.0 kept in its settings file is moved to the keyring after the first
successful authentication, then removed from the file. When there is no keyring, or it
stays locked, the manager asks for the key in each session and writes it nowhere.

### Model pages

A page shows the required display name and the options of the category, listed in
[Models](models.md#recommended-options). Upscalers have no options and no
explicit-content switch. The **Files** group lists the files of a model that has several,
and marks the missing ones, which the model list shows too.

### Adding a model

**Add Model** takes the HTTPS address of the model and of its companions, with the
recommended options of its category. For a service on this computer, **Browse…**
beside each address chooses a local file instead; see
[Installation sources](models.md#installation-sources). A model without a name is given
its file's name, to be edited as wanted.

The dialog follows the installation; on success it closes and the new model is selected.
Closing it during the installation cancels it and removes its partial files. An error
keeps what was entered. The service runs one installation at a time for all its clients,
with no waiting list.

### Optional files

**Optional Files…**, in the menu of a model's page, adds, replaces or removes the companions of an installed model. Remove
the attached file first, then give the address or file of its replacement. The model, its
other companions, its options and its classification stay as they are. The companions of
a model that is queued, running or receiving files cannot be removed. The matching
protocol operation is described in [Models](models.md#shared-companions).

### Animation models

The form takes the diffusion model, the optional high-noise model and LoRAs, and for the
VAE and the text encoder either an installed companion or a new one from an address or a
file. New companions are installed first, each named after its file, then the model with
their IDs, one installation at a time. Closing the form cancels the running installation;
the companions already installed stay and can be selected again. **Optional Files** attaches
or removes the high-noise model and the LoRAs, and attaches again a file reported missing.

The page of an animation model also edits its default video options, grouped as Video,
Sampling, LoRA, Cache, Memory and VAE tiling. An empty field means no model default, so a
job uses `sd-cli`'s own. A value outside its range shows a message and blocks Save.

### Presets

**Presets…**, in the main menu, edits the generation presets and the editing qualities; see
[Presets](presets.md).

## nukleusctl

`nukleusctl` manages the models of the service of this computer, without a graphical
session and without a key:

```sh
nukleusctl list
nukleusctl add https://huggingface.co/owner/repo/resolve/main/model.gguf --category upscaler --display-name "Upscaler"
nukleusctl add https://example.com/projector.gguf --category companion --companion-type mmproj --display-name "Vision projector"
nukleusctl add https://example.com/model.gguf --category llm-chat --display-name "Chat" --mmproj-model companion:projector.gguf
nukleusctl add https://example.com/edit.safetensors --category image-generation --display-name "Image model" --vae https://example.com/vae.safetensors
nukleusctl attach image-generation:existing.gguf --model-type diffusion --clip-l https://example.com/clip_l.safetensors --clip-g https://example.com/clip_g.safetensors --vae https://example.com/vae.safetensors
nukleusctl delete upscaler:model.gguf
```

Use `--help` for all options. The animation commands are in
[Models](models.md#animation-models). Until version 0.6.0 these were commands of
`nukleus-manager`, with the same options and exit codes.
