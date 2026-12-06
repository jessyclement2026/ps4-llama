# PS4 Llama

A lightweight, self-contained local AI & LLM inference payload for the PlayStation 4 built on [`llama.cpp`](https://github.com) and [`ps4-payload-sdk`](https://github.com/ps4-payload-dev/sdk). **PS4 Llama** embeds its entire dark-mode Web UI inside a single `.elf` binary, letting you run `.gguf` language models natively on the PS4's AMD Jaguar CPU and stream real-time AI responses directly to any desktop, phone, or PS4 browser with zero external files or internet connection required.

## Screenshots

| Testing |
| :---: | :---: | :---: |
| ![Testing](1.png) |

## Features

- **Native On-Console LLM Inference (`llama.cpp`)**:
  - Runs `.gguf` models (`Qwen2.5`, `Qwen2`, etc.) directly on the PS4's x86-64 AMD Jaguar CPU (`AVX` + `F16C` optimized, no AVX2/FMA required).
  - Custom `mmap` pool allocator tailored for OrbisOS flexible memory limits (`sceLibcHeapSize`).
- **Real-Time Token Streaming (SSE)**:
  - Streams tokens live to the browser as they are generated, displaying token count, generation speed (`tok/s`), and active KV cache usage (`ctx`).
  - Automatic multi-turn KV cache reuse for instant follow-up replies without re-evaluating prior conversation history.
- **Built-in Web Chat Studio**:
  - Automatically scans `/data/llama` for `.gguf` models and populates a 1-click model selector.
  - Formats fenced code blocks (` ``` `) with language headers and individual **`📋 Copy`** buttons plus full-message copy support (compatible with plain `http://` LAN connections).
  - Includes **New Chat** (KV cache reset), **More Projects** link, and **Exit** controls.
- **Safe Single-Load & Boot-Session Lock**:
  - Automatically removes the model loader once a model is active in RAM and persists a kernel boot-time lock (`kern.boottime`) to prevent out-of-memory crashes if the payload is restarted without rebooting the console.

## Building

Requires [`ps4-payload-sdk`](https://github.com/ps4-payload-dev/sdk), `cmake`, and `xxd`:

```bash
chmod +x build.sh libs.sh
./build.sh
```

`build.sh` automatically fetches the SDK (if needed), builds `llama.cpp` (`b13016`) as static libraries via `libs.sh`, packs `index.html` into `index_html.h`, and compiles **`ps4-llama.elf`**.

## Usage

1. Create `/data/llama` on your PS4 (via FTP or USB) and copy one or more small `.gguf` models into it (recommended: `Qwen2.5-0.5B-Instruct-Q4_0.gguf` or `Qwen2.5-0.5B-Instruct-Q4_K_M.gguf`).
2. Enable **BinLoader Server** in GoldHEN Settings on your PS4.
3. Send `ps4-llama.elf` to your PS4 (port `9090` or `9020`):
   ```bash
   nc -w 2 <PS4_IP> 9090 < ps4-llama.elf
   ```
4. Open `http://<PS4_IP>:8940` in any browser on your local network.
5. Select your `.gguf` model from the dropdown, click **Load**, and start chatting.

## HTTP API Endpoints

| Endpoint | Method | Description |
| :--- | :--- | :--- |
| `/` | `GET` | Serves the embedded **PS4 Llama** Web UI |
| `/status` | `GET` | Returns JSON with loaded model name, boot-lock state, and `.gguf` list in `/data/llama` |
| `/load?model=<file.gguf>` | `GET` | Loads the specified `.gguf` model from `/data/llama` into PS4 RAM |
| `/chat?q=<prompt>` | `GET` | Streams Server-Sent Events (`text/event-stream`) tokens and generation metrics |
| `/clear` | `GET` | Resets the active conversation and clears the KV cache |
| `/exit` | `GET` | Unloads resources and stops the **PS4 Llama** payload cleanly |

## Tested Models

Place your `.gguf` model files inside `/data/llama` on your PS4 before launching **PS4 Llama**:

- `qwen2.5-0.5b-instruct-q4_k_m.gguf`
- `qwen2.5-0.5b-instruct-q2_k.gguf`

---

## Credits & License
- **Inference Engine:** [ggml-org / llama.cpp](https://github.com/ggml-org/llama.cpp).
- **SDK:** [ps4-payload-dev / ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk).
- **Models & Hosting:** [Qwen (Qwen2.5-0.5B-Instruct-GGUF)](https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF/tree/main) on [Hugging Face](https://huggingface.co).
- **License:** **GPL-3.0-or-later**
---

## Support / Donations

If **PS4 Llama** helped you explore local AI on your PS4 and you'd like to support further PS4 homebrew development:

- **Bitcoin (BTC):** `bc1qt9wxjtq6th3nxmkwg5pa8jhskrn29z6zd7nvum`

Starring the repository (⭐) or sharing test results on other PS4 firmwares also helps a lot!
