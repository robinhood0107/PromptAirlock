# Prompt Airlock

Prompt Airlock checks Korean workplace prompts and attachments before sending them to an external model. It replaces sensitive values with pseudonyms and restores the values issued for that request when the model replies. Organization policy can hold a request for approval or block it.

[한국어](README.md) | [Docker setup](#deployment) | [Reports and presentations](#reports-and-presentations)

## Demo

![LibreChat with a synthetic contract attached](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/briefing-reply.png)

The example asks for the contract number and delivery quantity. Users can preview a request before sending it, attach a supported document, and choose an administrator-provided model. Deployments with personal keys enabled also show each user's own model connections.

Administrators configure central models, inference settings, source keys, and protection rules. The local console checks configuration and shows audit summaries. [Chat apps and account setup](docs/chat-app-guide.md)

## Deployment

### Portainer

Use Docker Standalone with Compose 2.24.2 or newer.

1. Open the Raw Compose file and paste it into the existing stack's editor. Keep the stack name, data path, and provider settings. For a new stack, use `Add stack → Web editor`. [Raw Compose file](https://raw.githubusercontent.com/robinhood0107/PromptAirlock/main/deploy/librechat/compose.portainer.yaml)
2. Enter a provider URL, model, and credentials for a new stack. The NAS guide explains the environment variables and first sign-in. [NAS setup guide in Korean](deploy/librechat/portainer-nas.md)
3. Update the stack. Both Gateway services pull `latest` when the stack is deployed. Sign in to LibreChat after the Gateway is healthy.

### Use an approved registry image

In `deploy/librechat/.env`, set `PA_GATEWAY_MODEL_DIR` to the approved installation bundle's `share/models` directory. The default repository is `pjjpjj111/prompt-airlock`. Set `PA_GATEWAY_IMAGE_REPO` when using a different approved repository. Use the same runtime files as in step 2. In `deploy/librechat/`, run:

```bash
docker compose -p librechat-local -f compose.yaml -f compose.image.yaml config --images
docker compose -p librechat-local -f compose.yaml -f compose.image.yaml pull
docker compose -p librechat-local -f compose.yaml -f compose.image.yaml up --no-build --pull never -d
docker compose -p librechat-local -f compose.yaml -f compose.image.yaml ps
```

## Quick start

### 1. Build on Windows or Ubuntu

Install Git, CMake 3.28 or newer, Ninja, and Rust with Cargo. Windows needs the Visual Studio 2022 C++ workload, Windows SDK, and clang-cl. Ubuntu or WSL needs GCC 14 and g++-14. The Rust version is in [rust-toolchain.toml](vault/rust-toolchain.toml).

```bash
git clone https://github.com/robinhood0107/PromptAirlock.git
cd PromptAirlock
```

On Windows, run this block in PowerShell.

```powershell
$env:VCPKG_ROOT = Join-Path $HOME 'src\PromptAirlock\vcpkg'
if (-not (Test-Path (Join-Path $env:VCPKG_ROOT '.git'))) {
  New-Item -ItemType Directory -Force -Path (Split-Path $env:VCPKG_ROOT) | Out-Null
  git clone https://github.com/microsoft/vcpkg.git $env:VCPKG_ROOT
}
git -C $env:VCPKG_ROOT checkout 19780d9cdf84d0944cf9a318666703b89ab6629c
& (Join-Path $env:VCPKG_ROOT 'bootstrap-vcpkg.bat') -disableMetrics
tools\win-dev.cmd cmake --workflow --preset win-debug
```

On Ubuntu or WSL, use a Bash login shell.

```bash
export VCPKG_ROOT="$HOME/dev/vcpkg"
if [ ! -d "$VCPKG_ROOT/.git" ]; then
  mkdir -p "$HOME/dev"
  git clone https://github.com/microsoft/vcpkg.git "$VCPKG_ROOT"
fi
git -C "$VCPKG_ROOT" checkout 19780d9cdf84d0944cf9a318666703b89ab6629c
"$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
tools/wsl-dev.sh cmake --workflow --preset linux-gcc14
```

Check that CTest reports zero failures. Use the [mock provider guide](docs/local-mock-smoke.md) to send one allowed request and one blocked request before connecting a provider.

### 2. Start LibreChat with Docker

Use a Linux amd64 server with Docker Engine and Compose v2. Copy [`.env.example`](deploy/librechat/.env.example) to `.env` in `deploy/librechat/` and replace every placeholder. Keep the file private. Generate a separate `openssl rand -hex 32` value for each password, JWT secret, and `CREDS_KEY`. Use `openssl rand -hex 16` for `CREDS_IV`. Put the Gateway-issued `o-only` source token in `PROMPT_AIRLOCK_TOKEN`.

Place the Gateway's `config.json`, `certs/`, and `secrets/` in `deploy/librechat/gateway-runtime/`. LibreChat uses `certs/ca.pem` from that directory. Use `ALLOW_REGISTRATION=true` to create the first account. [Configuration details in Korean](deploy/librechat/README.md#로컬-시작)

From the repository root, package the Linux build and start Compose.

```bash
build="$HOME/.cache/prompt-airlock/main/linux-gcc14"
bash deploy/native/linux/package.sh "$build" "$PWD/deploy/gateway/dist"
cd deploy/librechat
docker compose -p librechat-local config --quiet
docker compose -p librechat-local build gateway
docker compose -p librechat-local pull api mongodb
docker compose -p librechat-local up --pull never -d
docker compose -p librechat-local ps
```

### 3. Sign in and send a test request

Open `http://127.0.0.1:3080` on the Docker host. From another computer, run `ssh -N -L 3080:127.0.0.1:3080 user@server` and open the same address. Create the first account, set `ALLOW_REGISTRATION=false` in `.env`, then restart the app.

```bash
docker compose -p librechat-local up --no-deps --force-recreate --pull never -d api
```

Choose an administrator-provided model and send a synthetic prompt. Personal keys are optional. In a deployment with personal keys enabled, the model menu has a `Set API Key` action next to each Personal connection. [Personal keys and account management in Korean](docs/librechat-personal-accounts.md)

## Implementation and tests

The C++23 Gateway applies source and policy checks, detects sensitive values, and calls the language model only for requests that pass. A separate extractor reads supported attachments. The Rust Vault stores request-scoped mappings over local IPC. [Architecture](docs/structure.md)

| Check | Result | Scope |
|---|---:|---|
| Pseudonym restoration | 200/200 | Four synthetic workplace scenarios, 50 cases each |
| Original synthetic emails found in outbound records | 0/26 | 14 live-provider and 12 mock-provider records |
| Concurrent restoration and isolation | 100/100 | Four concurrent sessions using a mock model |
| Answers from attached documents | 6/6 | TXT, text PDF, DOCX, XLSX, HWPX, and HWP 5.0 |

[Restoration](https://github.com/robinhood0107/PromptAirlock/issues/322), [Outbound review](https://github.com/robinhood0107/PromptAirlock/issues/338), [Concurrency](https://github.com/robinhood0107/PromptAirlock/issues/316), [Attachments](https://github.com/robinhood0107/PromptAirlock/issues/359)

## Reports and presentations

| Material | Links |
|---|---|
| Preliminary research report | [LaTeX report PDF in Korean](https://robinhood0107.github.io/prompt-airlock-webslide/preliminary-report.pdf), [English summary](https://robinhood0107.github.io/prompt-airlock-webslide/preliminary-report.en.md) |
| Monthly progress report | [September progress and October plan](https://robinhood0107.github.io/prompt-airlock-webslide/2026-10/) |
| Midterm report | [Slides](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/), [speaker notes](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/script.md), [videos and screenshots](https://robinhood0107.github.io/prompt-airlock-webslide/middle-presentation/media/presentation-offline.zip) |
| Final report | [Slides](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/), [speaker notes](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/script.md), [offline ZIP](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing-offline.zip) |
| Synthetic document demo | [Demo slide](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/#documents), [MP4](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing.mp4), [WebM](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/media/office-briefing.webm), [Docker demo guide](https://robinhood0107.github.io/prompt-airlock-webslide/final-presentation/docker-demo.md) |

[Materials repository](https://github.com/robinhood0107/prompt-airlock-webslide)

## License

[AGPL-3.0-only](LICENSE) | [Third-party notices](THIRD_PARTY_NOTICES.md)
