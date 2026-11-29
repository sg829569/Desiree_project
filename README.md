# Desiree AI Core Hub (C++)

A self-contained Visual Studio C++ rebuild of the original Python project. No Qt, Python, VTube Studio, or external SDKs are required — only Windows 10/11 and Visual Studio with the Desktop development with C++ workload.

## Build

1. Open `Desiree.sln` in **Visual Studio** (not VS Code).
2. Select **x64** and **Release** (or Debug).
3. Build → Build Solution (`Ctrl+Shift+B`).
4. The executable lands in `bin\x64\Release\Desiree.exe`. MSBuild copies `config.json` next to it automatically.

Or build from PowerShell with `.\build.ps1` (both Debug and Release). To rebuild automatically whenever a C++ source/project file changes, run `.\watch_build.ps1` in a separate PowerShell window. It watches `*.cpp`, `*.h`, `*.hpp`, `*.rc`, `*.vcxproj`, `*.vcxproj.filters` and `Desiree.sln`; PowerShell scripts, `config.json` and markdown changes are ignored.

Links are handled by `#pragma comment(lib, ...)` for `d3d11`, `dxgi`, `d3dcompiler`, `windowscodecs`, `winhttp`, `wininet`, `sapi`, `shell32`, and `comdlg32`. The binary is a console-subsystem exe so terminal mode behaves like a normal CLI; GUI mode detaches from the console on startup, so no black window is left behind.

## Run

- **GUI:** run `.\run_desiree.ps1 -Offline` (or `-Mode offline`, `-Vrm "C:\avatar.vrm"`, `-Anim wave`) from PowerShell. By default this follows `bin\x64\Release\data\gui.log` in the console and exits as soon as the GUI window closes; use `-NoLog` for a detached launch that returns immediately. AI reasoning is printed as an indented `Thought` block, and the offline model's local intent summary is shown the same way. Add `-Desktop` to put the GUI in desktop overlay mode (or tick `View > Desktop overlay over desktop` in the ImGui menu once the GUI is running).
- **Terminal chat:** `.\run_desiree_cli.ps1` (or `.\run_desiree_cli.ps1 -Mode offline`, `-Mode opencode`).
- **Direct:** `Desiree.exe`, `Desiree.exe --anim wave`, `Desiree.exe --vrm "C:\avatar.vrm"`, `Desiree.exe --fallback`, `Desiree.exe --desktop`, `Desiree.exe --cli --auto`, `Desiree.exe --cli --online`, `Desiree.exe --cli --opencode`, `Desiree.exe --dump-vrm "C:\avatar.vrm"`, `Desiree.exe --dump-vrm "C:\model.pmx"`.

`--auto` pings the configured provider host with WinHTTP. If it answers and an API key is configured, the app uses the online API; otherwise it falls back to Ollama. **OpenCode** is a fourth selectable mode: it talks to a running OpenCode service over its local HTTP API and uses OpenCode's configured model/agent. You can override the mode at any time with the Mode combo in the GUI or `/mode auto|online|offline|opencode` in the terminal. On first run, the app finds the old `desiree_chat_history.json` in the project root, sanitizes it, and writes the clean version to `bin\x64\Release\data\history.json`.

## What was fixed from the Python version

| Old problem | Fix here |
|---|---|
| Backend imported from the Desktop, but project lives in Documents | No Python import; everything is compiled into one exe |
| `MODEL_NAME` / `HISTORY_FILE` undefined | Configuration is explicit in `config.json` |
| `is_text_german()` returned filtered text, so replies always hit the fallback | Real boolean check, plus a final German-word scrub |
| PowerShell TTS fired at import and blocked startup | SAPI5 `ISpVoice` on a dedicated COM thread, `SPF_ASYNC` |
| TTS blocked the GUI thread | Speech queue with its own worker |
| SAPI5 selected the wrong German voice | Katja token was restored in HKLM/WOW; both CLI and GUI report `Microsoft Katja Desktop - German` |
| VTube Studio auth never completed | VTube Studio removed; built-in DirectX11 VRM renderer instead |
| `wttr.in` parsed as JSON without `?format=j1` and hardcoded "Orange, NJ" | Proper `?format=j1` request, real location and conditions |
| Chat history had an orphan assistant reply and junk fallback entries | Migration sanitizes the legacy file, repairs ordering, keeps the persona, caps length, atomic writes |
| System prompt built but never sent to the model | Always message 0 in the API request |
| No internet awareness | `InternetGetConnectedState` + a real HTTP probe, every 20 seconds |

## 3D renderer

- Reads `.vrm` and `.glb` (glTF 2.0 binary) directly — both **VRM 0.x** (`VRM` / `blendShapeMaster`) and **VRM 1.0** (`VRMC_vrm` / `expressions`).
- Also reads **MikuMikuDance `.pmx` 2.0/2.1** models: vertices, faces, bones, BDEF weights, materials, diffuse textures, alpha, and separate TGA decoding (Windows WIC cannot read TGA). PMX textures are resolved from the model folder, plus `tex`, `toon` and `sp` subfolders. The model is normalised to 1.8 units tall and framed from its real bounds; `data\render_debug.txt` records the measured bounds, node scale, vertex counts and detected rig bones after each load.
- The default avatar in `config.json` is your `C:\Users\sg829\Downloads\Mobile Devices\Lacrimosa\Lacrimosa.vrm` (VRM 0.x, 603 nodes, 46 materials, 8 textures).
- Custom GLB/PMX parsers, accessor reader (all glTF component types), node/skin hierarchy, GPU skinning, morph-target expressions for VRM, MToon-ish toon shading, and WIC-decoded textures.
- Drag to orbit, wheel to zoom, right-click to reset. Expression dropdown drives VRM blend shapes (Joy/Angry/Sad/Fun/Blink/etc., names come from the file).
- GPU skinning uses a sized structured buffer, so the full skeleton is supported (`Lacrimosa.vrm` uses 541 joints); the old 256-bone constant-buffer cap that stretched the model is gone. The shader declares the bone matrices as `StructuredBuffer<float4x4>`; HLSL reads structured-buffer matrices as column-major and ignores `row_major` inside a template, so the CPU transposes each `XMFLOAT4x4` before upload. This was the reason animated limbs only shifted instead of bending.
- Presentation uses one discard-model swap chain (`DXGI_SWAP_EFFECT_DISCARD`) on the main window. The 3D viewport is no longer a child HWND; DirectX draws the avatar into the viewport rectangle, then ImGui draws the whole UI over the same back buffer. `WM_PAINT` is validated instead of painting a class brush over DirectX frames.
- Limitations: PMX supports the preset skeletal clips but not IK, rigid-body physics or PMX morphs; there is no spring-bone physics, no full MToon shader feature set, and external `.gltf` files with separate `.bin` are not supported (use `.vrm`/`.glb`).

## Animation

The avatar always has a subtle idle breath/sway. The GUI has `Idle`, `Wave`, `Nod`, `Happy`, `Dance`, `Shy` and `Think` buttons, and the CLI has `/anim idle|wave|nod|happy|think|shy|dance`. Animation drives the real VRM/MMD bones (`頭`, `首`, `上半身`, `右腕`, `右ひじ`, `右手首`, English equivalents, etc.) and returns to idle after the clip ends. PMX bones and BDEF weights are parsed into the same skin format, so PMX models play these clips too; IK, physics and PMX morphs are not implemented.

Clips now combine **joint rotations and small joint translations**. Rotations are applied around each posed bone pivot (X = nod, Z = raise arm), while translations move hands, hips and head along model-space axes and scale with the model radius. For example, Wave lifts the right upper arm, bends the elbow, oscillates the hand, and slides it outward; Dance sways and lifts the hips while counter-rotating the upper body. The TTS speaking envelope also drives small head/arm gestures and vowel visemes, like Riko's loudness-driven `aa` expression but generated locally without browser audio APIs.

When a frame is captured, `data\animation_debug.txt` records the live clip/time and each rig bone's skin offset and rotation in degrees. Verification on the current build: VRM Wave changed the right upper arm from `rotation=37.8deg` at idle to `80.8deg` with a large translation, PMX Wave changed it from `1.3deg` to `94.4deg`, and the frame diff covered ~3% of the image in both models. `data\renderer_error.txt` was absent.

The model can also choose a clip: the AI is asked to append one optional tag such as `[anim:wave]` to its reply. Desiree strips the tag before showing, speaking or storing the message, logs the choice, and plays the clip. If the model omits the tag, a keyword fallback still picks a clip from words like "wave", "nod", "dance", "think", "blush" or "thank". This is Desiree's own small clip system; Riko's public repository only contains lip-sync, not its paid self-selected animation source.

## Dark GUI and live trace

The GUI uses a dark title bar and controls. A `Live logs / AI thinking` pane shows timestamped progress, model load details, network checks, mode changes and the selected animation. It is mirrored to `bin\x64\<Config>\data\gui.log`, which `run_desiree.ps1` follows in the console until the GUI exits. Provider reasoning is written to the log as `[THINK] ...` when Ollama, an OpenAI-compatible provider or OpenCode emits it. The launcher renders every `[THINK]` line as a distinct `Thought` block, like an agent's reasoning panel. Because the fast offline `/api/generate` route has no reasoning stream, Desiree emits a short local intent summary there (for example, "Senpai is asking about local drive space; I should report the injected C: numbers instead of guessing.") so the console still shows what she is doing.

## Desktop overlay

- **Desktop overlay mode** makes the AI GUI itself an overlay over the user's desktop: a transparent 3D viewport that floats above the wallpaper and sits below the taskbar, with the avatar painted over whatever is on the desktop. The user can enable it per launch (`Desiree.exe --desktop` / `.\run_desiree.ps1 -Desktop`) or at runtime with `View > Desktop overlay over desktop` in the ImGui menu. `config.json` stores it as `desktop.enabled`.
- The window is switched to a borderless (`WS_POPUP`) layered window (`WS_EX_LAYERED`) and positioned over the Windows work area, so the taskbar stays above the viewport and the viewport is above the wallpaper. The DirectX11 swap chain keeps an alpha-capable back buffer (`B8G8R8A8_UNORM`) and the renderer clears to alpha 0, so only the 3D model is composited and the desktop shows through around it.

## Font and ImGui overlay

The GUI font is `assets\Ubuntu-Regular.ttf`, loaded privately with `AddFontResourceExW` and applied to every Win32 control; no system install is required. Buttons use a custom `DesireeBlackButton` window class so Windows 11 theming cannot repaint their pure-black faces.

Dear ImGui v1.93.0 WIP is vendored in `vendor\imgui` and drawn on the same DirectX11 swap chain after the avatar, with no external dependency. ImGui now covers the whole window: a top menu bar (File, AI, Actions, Avatar, View) and a left panel with chat, seven animation buttons, expression/mode selectors, model status and the live trace. The avatar occupies the remaining right-hand rectangle. Mouse and keyboard messages are offered to ImGui first; the `View > Win32 controls (fallback)` checkbox restores the hidden legacy controls when needed. Start with `--fallback` (alias `--win32-controls`) to show them immediately. The restored Win32 toolbar sits at `x=32`, spans 1180 px and is dark-drawn via `NM_CUSTOMDRAW`; it includes the Disk button for the C: drive check.

## Images / seeing the desktop

- **Capture Desktop** (GUI) or `/screenshot` (terminal) grabs the whole virtual screen via GDI, downscales to 960 px, compresses the PNG through WIC (110 KB instead of the old uncompressed 3.7 MB), saves `data/desktop_capture.png`, and attaches the image to your next message. Vision requests intentionally use only the system persona and the current screenshot message so a CPU-only 4B model does not waste its budget replaying old chat.
- Online: sent as an OpenAI-compatible `image_url` data URI. Offline: sent in Ollama's `images` array. OpenCode: sent as a `data:image/png;base64,...` file attachment on the session prompt.
- Weather is a separate local HTTP tool, not a model call.

## File tools and C: drive access

The AI can answer a plain-language question about the C: drive (`/disk`, or the GUI `Actions > C: drive size` / fallback toolbar `Disk`) using `GetLogicalDriveStrings` + `GetDiskFreeSpaceEx`. Recent smoke result: `C: total=237.0 GiB used=226.5 GiB free=10.5 GiB`.

File operations use explicit tags: `[file:list path=C:\dir]`, `[file:read path=C:\file.txt]`, `[file:write path=C:\file.txt]TEXT[/file]`, `[file:delete path=C:\file.txt]`, `[file:move from=C:\a.txt to=C:\b.txt]` and `[file:mkdir path=C:\dir]`. They act only when the user actually requested a file operation, require absolute paths under `C:\`, and refuse protected roots/secret-looking names. Writes/deletes/moves are backed up under `data\backups`. `InterpretFileRequest()` also handles direct commands such as "create a file at C:\x.txt with the text hello" when the model returns prose instead of a tag.

## Verification frames

Create `bin\x64\<Config>\data\capture_frame.request` while Desiree is running. The next composited frame is written to `data\frame_capture.png` (D3D scene plus ImGui), and `data\animation_debug.txt` records the pose used for that frame. This is the reliable capture route in this environment: external `gfxcapture` and GDI window capture returned black frames. `data\fallback_screen.png` / `fallback_toolbar_final.png` show the Win32 fallback controls; `fallback_toolbar_final.png` was captured after the toolbar was widened and custom-drawn.

## config.json

Fill `online.apiKey` for online mode. The default endpoint is OpenAI-compatible so it also works with OpenRouter, Groq, Together, or a local llama.cpp server exposing an OpenAI-compatible route (`llama serve -hf ggml-org/Qwen3.5-0.8B-GGUF`, then set `online.baseUrl` to `http://127.0.0.1:8080/v1`). Change `online.baseUrl`, `online.model` and `online.visionModel` to match your provider. Never share your key or commit a filled config.

Offline mode expects Ollama at `http://127.0.0.1:11434` with a vision-capable model. Ollama 0.40.19 and the Qwen3-VL 4B variants are installed on this machine. The app defaults to `desiree-qwen3vl-4b-8k-nothink:latest`. With `"think": false`, plain text chat uses Ollama's `/api/generate` with `raw: true`, which bypasses the qwen3-vl-thinking renderer: replies appear in seconds instead of minutes. The prompt is flattened onto one line and the request uses a single `"\n\n"` stop token; multiple stop tokens and blank lines in the prompt made Ollama stop before generation and return `""` with `eval_count=1`. If that still happens, Desiree automatically retries with a short recovery prompt containing only the current turn. Screenshots still use `/api/chat` so the image is attached properly. Set `"think": true` under `offline` in `config.json` to use `/api/chat` with a visible reasoning stream; that path is slower and the 4B model can consume its budget before answering. To re-pull the base model:

```powershell
ollama pull qwen3-vl:4b
```

The 2B and 4B models cannot be merged into one set of weights, so the installed default is a 4B variant from your fallback choice. You can still switch the app to `qwen3-vl:2b` by changing `offline.model` and `opencode.model` if you pull that model later.

### OpenCode backend

OpenCode CLI 2.4.1 is installed. Start its background service once with:

```powershell
opencode service start
```

Desiree reads the service URL and the randomly generated password from OpenCode's local `service.json`, so you do not need to paste the password into `config.json`. The `opencode` section is optional:

```json
"opencode": {
  "url": "",
  "password": "",
  "agent": "",
  "model": "ollama/desiree-qwen3vl-4b-8k-nothink:latest",
  "directory": ""
}
```

- Leave `url` and `password` empty for auto-discovery of the local service.
- `agent` is optional; leave it empty to use OpenCode's default agent.
- `model` uses `providerID/modelID`; the active local default is `ollama/desiree-qwen3vl-4b-8k-nothink:latest`. The bin-local alias `ollama/desiree-chat-fast` in `opencode.jsonc` is not loaded by the currently running OpenCode service (rooted at `C:\Users\sg829`), so it is only a template for a service started from this folder. `build.ps1` copies `opencode.jsonc` beside each exe.
- `directory` is optional; leave it empty to use the executable's directory as the OpenCode location.

The bridge keeps one OpenCode session ID in `data/opencode_session.txt`. Text replies use OpenCode's `generate` route with the Desiree persona and recent chat history in the prompt; screenshots use the `prompt` route with a PNG file attachment.

### Persona

Desiree answers and thinks like a girl: a sweet, shy girl AI with a soft, warm and caring personality. The default persona lives in `Desiree/Config.cpp` (`kDefaultPersona`) and the offline prompt in `Desiree/Ai.cpp` (`OfflinePersona`); OpenCode prompts reuse the offline wording. The instruction set keeps replies to one short paragraph of simple English, never breaks character, and never mentions being an AI or a model. Override with the `persona` key in `config.json`.

## Small local model shortlist (kept Ollama for these)

Measured/download sizes from the Ollama model library and a November 2026 vision-model survey (sources below). All accept images, so they can read your desktop captures; all work through the offline path above.

| Model | Pull command | Download | Notes |
|---|---|---|---|
| Qwen3-VL 4B | `ollama pull qwen3-vl:4b` | 3.3 GB | Best balance here: strong code-from-screenshot, decent roleplay via the persona prompt, 256K context, OCR |
| Qwen3-VL 2B | `ollama pull qwen3-vl:2b` | 1.9 GB | Smallest practical option with real vision + text quality; weaker at dense text |
| Qwen3.5 2B | `ollama pull qwen3.5:2b` | 2.7–3.1 GB | Newer general model with vision; good if 2B Qwen3-VL feels too weak |
| Gemma 4 E4B | `ollama pull gemma4:e4b` | 6.6–9.5 GB | Noticeably better general/vision quality, still fits an 8 GB GPU; needs more RAM |
| Moondream 2 | `ollama pull moondream` | ~1.7 GB | Tiny and fast, but only basic image Q&A — weak for code and roleplay |
| FrogNano 4B | GGUF (Hugging Face) | ~2–3 GB | New 2026 multimodal 4B; community GGUF, not official Ollama library |

Roleplay on 2B/4B models is mostly driven by the persona system prompt rather than the base model. If roleplay matters as much as code, Gemma 4 E4B or Qwen3-VL 8B (6.2 GB) are the next step up; both still fit 8 GB cards. Cloud online models (GPT-4o-mini class or better) are stronger at roleplay and ambiguous screenshots, which is why online mode is kept alongside Ollama.

### Reference projects you shared

- [rayenfeng/riko_project](https://github.com/rayenfeng/riko_project) is a small Python reference for the same companion loop: persona in one config, chat history on disk, a VRM in the browser via three-vrm, and lip-sync driven by audio loudness. Nothing was vendored. Its loudness-driven `aa` idea is implemented here as TTS-envelope visemes plus head/arm gestures, alongside Desiree's own skeletal clips.
- [ggml-org/llama.cpp](https://github.com/ggml-org/llama.cpp) is useful as an alternative local inference server. Its `llama serve` exposes an OpenAI-compatible API, so Desiree can use it through `online.baseUrl` without Ollama. Ollama remains the default because it already manages the vision model and variants here.
- [jstzwj/MikuDanceStudio](https://github.com/jstzwj/MikuDanceStudio) is a C++/DirectX9 MMD-style studio with PMD/PMX, VMD motion, morphs, IK, Bullet physics and MME effects. Its bone-axis handling was read as a behavior reference for MMD-style joint motion; nothing was vendored. It is far heavier than Desiree's current PMX mesh/texture/skeleton support.
- [emilianavt/OpenSeeFace](https://github.com/emilianavt/OpenSeeFace) is a CPU ONNX face/landmark tracker that sends results over UDP. It could later drive webcam face tracking and mouth/eye expressions, but it is not an avatar renderer and was not integrated.
- [emilianavt/VSeeFaceManual](https://github.com/emilianavt/VSeeFaceManual) documents VSeeFace, including its VRM 0.x support and VMC protocol. It is helpful as a behavior/protocol reference for future face tracking or external-app control; Desiree still loads VRM directly and also supports VRM 1.0. Nothing was vendored.

Sources:
- https://ollama.com/library/qwen3-vl (sizes, vision/OCR and visual-coding notes)
- https://www.promptquorum.com/power-local-llm/local-vision-models-llava-ollama-2026 (2026 VRAM comparison)
- https://ollama.com/library/gemma4
- https://huggingface.co/richardyoung/FrogNano-4B-2609-GGUF

## Files

- `Desiree.sln`, `Desiree/Desiree.vcxproj` — Visual Studio solution/project.
- `Desiree/*.cpp`, `Desiree/*.h` — application, AI clients, history, TTS, GLB/VRM/PMX parsers, DirectX11 renderer.
- `config.json` — local settings (edit this, not the source).
- `build.ps1`, `watch_build.ps1` — manual build and C++-only change watcher.
- `run_desiree.ps1`, `run_desiree_cli.ps1` — launchers.
- `data/` — migrated history, screenshots, the live `gui.log`, the renderer diagnostic dump, and the saved OpenCode session ID.
