# Troubleshooting

This guide covers the failure modes you are most likely to encounter while
importing subscriptions, starting `xray-core`, and routing traffic through
Xraya. Work through the checks in order and stop at the first failing step.

## General triage

```bash
# Core binary and version
ls -l /usr/bin/xray /usr/local/bin/xray 2>&1
/usr/bin/xray version 2>&1 | head -1

# Core path stored by Xraya
jq -r '.corePath // "(not set)"' ~/.config/Xraya/settings.json 2>&1

# Leftover core processes
ps -eo pid,etime,cmd | grep '[x]ray run'

# Local listeners
ss -lntp 2>/dev/null | grep -E ':1080[89]|:10085'

# Recent application log
tail -30 ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log

# Generated configuration and runtime state
ls -l ~/.local/share/Xraya/config/ ~/.local/share/Xraya/runtime/
```

The log page in the application displays the same records as
`app-YYYYMMDD.log`. Error identifiers have the form `XE-<LAYER>-<REASON>-<NNN>`
and are listed in [Error codes](#error-codes).

There are three distinct failure classes:

| Stage | Indicator | Meaning |
| --- | --- | --- |
| Import fails | `XE-SUB-*` in the log | The subscription could not be fetched or parsed. |
| Connection fails | `XE-CORE-*`, `XE-CONN-*`, `XE-NODE-*` | The core, its configuration, or the selected profile is invalid. |
| Connected but no internet | No error code, state is `Connected` | The node or the client-side proxy configuration is at fault. |

## Subscription import

### Invalid URL (`XE-SUB-URL-001`)

The URL is malformed, its scheme is not `http` or `https`, or the host is
empty. Copy the subscription URL again and check for leading or trailing
whitespace, full-width characters, or a duplicated `https://` prefix.

```bash
printf '%s' '<subscription-url>' | od -c | head -5
```

### Network failure (`XE-SUB-NET-002`)

The request timed out, DNS resolution failed, the server returned a non-2xx
status, or more than five redirects were followed.

```bash
curl -sS -L -o /dev/null \
     -w 'final=%{url_effective} code=%{http_code} redirects=%{num_redirects}\n' \
     '<subscription-url>'
getent hosts sub.example.com
```

If the subscription host is unreachable without a proxy, connect first and
retry through the local SOCKS listener:

```bash
curl -sS -x socks5h://127.0.0.1:10808 -I '<subscription-url>' 2>&1 | head -5
```

### Body too large (`XE-SUB-SIZE-003`)

Xraya aborts downloads larger than 2 MiB while the body is still arriving.
Request a filtered or compact subscription from the provider, or subscribe to
fewer groups.

### Unrecognized body (`XE-SUB-FMT-004`)

The response is neither valid base64, nor plain text containing `://`, nor a
comment-only document. The most common causes are an expired plan that returns
an HTML page, an invalid token that returns a JSON error object, or a truncated
URL.

```bash
curl -sS -L '<subscription-url>' -o /tmp/sub.raw \
     -w 'HTTP=%{http_code} SIZE=%{size_download}\n'
head -c 400 /tmp/sub.raw; echo
```

Interpretation:

| Output | Meaning |
| --- | --- |
| `vmess://`, `vless://`, `trojan://`, `ss://` lines | Plain-text subscription; inspect individual links. |
| A long base64 alphabet string | Base64 subscription; decode it manually. |
| `<!DOCTYPE html>` or `<html` | The provider returned a web page. |
| `{"error":"..."}` or `{"msg":"..."}` | The provider returned an API error. |
| `HTTP=403` | The token expired or was blocked. |
| `HTTP=404` | The subscription path is wrong. |
| `SIZE=0` | The server returned an empty body. |

Base64 payloads can be decoded without `python`:

```bash
tr -d '\r\n \t' < /tmp/sub.raw \
  | tr '_-' '/+' \
  | gawk '{n=length($0)%4; if(n==2) print $0"=="; else if(n==3) print $0"="; else print $0}' \
  | base64 -d 2>/dev/null | head -5
```

Use `awk` if `gawk` is unavailable. Xraya deliberately validates the base64
alphabet and rejects illegal characters instead of decoding around them.

### Empty subscription (`XE-SUB-EMPTY-005`)

The server returned zero bytes, only whitespace, or only comment lines such as
`#profile-title:` and `#subscription-userinfo:`. Confirm the response size and
contact the provider if the subscription exists but contains no nodes.

### Zero nodes after a successful decode

Every line failed to parse. Inspect line endings and validate one link at a
time:

```bash
head -5 /tmp/sub.raw | cat -A
grep -oE '^(vmess|vless|trojan|ss|hysteria2|hy2)://[^[:space:]]+' /tmp/sub.raw | head -1
```

Common causes:

| Symptom | Cause | Action |
| --- | --- | --- |
| `tuic://`, `ssr://`, `ssh://`, `wireguard://` | Protocol not supported by Xray-core | The node is stored but disabled. |
| `ss://` with `plugin=` | Plugin transports are not supported | The node is stored but disabled. |
| Missing UUID, password, or REALITY public key | Incomplete share link | Request a complete link. |
| Port outside `1..65535`, REALITY with WebSocket, unknown flow | Invalid field value | Request a corrected link. |
| IPv6 form such as `::1:443` | Ambiguous authority | Use the bracketed form `[::1]:443`. |

A leading `XE-NODE-PROTO-010` means the protocol is not supported by the
kernel; `XE-NODE-FIELD-011` means a required field is missing; and
`XE-NODE-VALUE-012` means a value is invalid.

### Subscription or node limit

Xraya keeps at most 50 subscriptions and 2000 profiles. The limit is reported
in the status bar and the log. Remove unused subscriptions from the node page.

## Connection failures

### Core path (`XE-CORE-NOPATH-020`, `XE-CORE-MISSING-021`)

`XE-CORE-NOPATH-020` means no core path is configured. `XE-CORE-MISSING-021`
means the configured file does not exist, is not a regular file, is not
executable, or cannot run on this architecture.

```bash
ls -l /usr/bin/xray
/usr/bin/xray version 2>&1 | head -1
uname -m
```

Xraya probes `/usr/bin/xray` at startup. Installations that place the binary in
`/usr/local/bin/xray` must set the path explicitly under Settings > Connection
> Core.

### Unsupported profile (`XE-CONN-NODE-DISABLED-033`)

The profile uses a protocol or transport that Xray-core does not implement,
for example `tuic`, `ssr`, `ssh`, `wireguard`, or Shadowsocks with a plugin.
Choose another node. If every node in a subscription has this problem, the
provider targets a different kernel.

### Configuration rejected (`XE-NODE-*`)

| Code | Condition |
| --- | --- |
| `XE-NODE-PROTO-010` | Protocol or transport not supported by the kernel. |
| `XE-NODE-FIELD-011` | Required field missing: server, port, UUID, password, Shadowsocks method, or REALITY public key. |
| `XE-NODE-VALUE-012` | Invalid value: port out of range, REALITY combined with WebSocket or HTTPUpgrade, unknown VLESS flow, or unsupported Shadowsocks method. |

Kernel-specific restrictions:

- REALITY supports `tcp` (`RAW`), `xhttp` and `grpc` only.
- VLESS requires `encryption: "none"`.
- A REALITY profile needs `security=reality`, `pbk`, `sid` and a valid
  `sni`.

### No free local port (`XE-CORE-PORT-024`)

Xraya tries 20 consecutive ports starting at the configured SOCKS and HTTP
ports (default `10808` and `10809`). Every candidate must be bindable on
`127.0.0.1`.

```bash
ss -lntp 2>/dev/null | grep -E ':108[0-2][0-9]'
```

Stop the process holding the port, or change the local ports under Settings >
Connection. Port changes apply to the next connection because they are part of
the generated configuration.

### Core refuses to start (`XE-CORE-START-023`)

This code covers a failed `-test` validation, a process that does not become
ready within 10 seconds, and an unexpected exit while running. Xraya appends
the first lines of the core output, with credentials removed, to the log.

Validate the generated configuration manually:

```bash
ls -lt ~/.local/share/Xraya/config/config.json \
       ~/.local/share/Xraya/runtime/config.json
/usr/bin/xray run -c ~/.local/share/Xraya/config/config.json -test 2>&1
echo "exit=$?"
```

Exit codes:

| Exit | Meaning | Action |
| --- | --- | --- |
| `0` | Configuration is valid; connectivity is not tested | Continue with the next section. |
| `23` | Configuration error | Read the `Failed to start: ...` message. |
| `255` | A non-Xray process holds a required port | Free the port. |
| `1` | The stats API could not be reached | Unrelated to the outbound connection. |
| `137` | The process was killed with `SIGKILL` | Restart the connection. |

Frequent `-test` messages:

| Message fragment | Cause |
| --- | --- |
| `invalid "password"` or `empty "password"` in a REALITY context | Invalid REALITY public key. |
| `failed to build REALITY config` | Missing or inconsistent REALITY fields. |
| `allowInsecure ... has been removed` | Removed parameter present in the profile. |
| `REALITY only supports` | REALITY combined with WebSocket or HTTPUpgrade. |
| `unknown config id` or `unknown transport protocol` | Unsupported protocol. |
| `not hysteria transport` | hysteria2 transport is not set to `hysteria`. |
| `address already in use` or `bind:` | Local port conflict. |
| `please add/set "encryption"` | VLESS user without `encryption: "none"`. |
| `without tls ... prohibited` | A public address used without TLS. |

Treat `exit=0` as the only stable success signal. Do not parse localized
log text.

### Unexpected disconnects

```bash
grep -E 'unexpected|exited|stopped' ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log | tail -10
dmesg 2>/dev/null | tail -30 | grep -iE 'oom|killed process'
```

An OOM kill requires freeing memory. If connectivity alternates between
working and failing while two core processes are present, see
[Stale processes](#stale-processes-and-ports).

## Connected but no internet

This class produces no `XE-` code. Verify the local proxy chain first.

```bash
# Listeners
ss -lnt | grep -E ':1080[89]'

# SOCKS5 through the tunnel
curl -x socks5h://127.0.0.1:10808 -s -o /dev/null \
     -w 'code=%{http_code} time=%{time_total}s\n' \
     --max-time 15 https://www.gstatic.com/generate_204

# HTTP inbound
curl -x http://127.0.0.1:10809 -s -o /dev/null \
     -w 'code=%{http_code}\n' --max-time 15 https://www.gstatic.com/generate_204

# Effective exit address
curl -x socks5h://127.0.0.1:10808 -s --max-time 15 https://api.ipify.org; echo
```

| Result | Meaning |
| --- | --- |
| `code=204` | The tunnel works; the browser or system proxy is misconfigured. |
| `code=000` with `Connection refused` | The local inbound is not listening; reconnect. |
| `code=000` with a timeout | The node is unreachable or the provider is throttling. |
| `curl: (97)` | The SOCKS handshake failed; the core is not ready. |

Use the `socks5h` scheme so that DNS resolution happens at the proxy. With
`socks5`, the local resolver is used and a poisoned DNS response looks like a
broken tunnel.

Client-side checks:

- Firefox uses its own proxy settings and does not follow the desktop proxy by
  default. Select manual SOCKS v5 at `127.0.0.1:10808` and enable remote DNS.
- GNOME: `gsettings get org.gnome.system.proxy mode` must return `'manual'`.
- KDE: System Settings > Network > Proxy > Manual.
- Chrome follows the desktop proxy; `--proxy-server="socks5://127.0.0.1:10808"`
  overrides it.
- Shell programs read `ALL_PROXY` and `HTTPS_PROXY`. Xraya can copy an
  `export` command from the bottom sheet or the tray menu.

Open <https://api.ipify.org> in the browser. It must return the node address,
not the local ISP address.

If the proxy works but one site does not open, test direct connectivity to
distinguish a blocked destination from a broken node:

```bash
curl -s -o /dev/null -w 'direct code=%{http_code}\n' --max-time 8 \
     https://www.gstatic.com/generate_204
```

## Logs

The log page starts empty when no events have been recorded. Clear the filter
field to show every record. Core output is appended with redaction applied;
credentials never appear in the log.

Relevant operations:

```bash
ls -lh ~/.local/share/Xraya/logs/
tail -f ~/.local/share/Xraya/logs/app-$(date +%Y%m%d).log
```

Log files rotate at 5 MiB and three files are retained. The in-window view
keeps the most recent 5000 lines.

## Stale processes and ports

Two core processes can share a port when `SO_REUSEPORT` is active, producing
intermittent connectivity. Check for duplicates:

```bash
ps -eo pid,etime,cmd | grep '[x]ray run'
```

Terminate leftovers before connecting again:

```bash
pkill -f 'xray run'
```

If the application exited without cleaning up, remove the runtime lock and PID
file only after confirming that no core process is running:

```bash
cat ~/.local/share/Xraya/runtime/xraya.lock 2>/dev/null
cat ~/.local/share/Xraya/runtime/xray.pid 2>/dev/null
```

The bundled `scripts/xraya-restore.sh` rebuilds the project and restores system
proxy settings left behind by an abnormal exit.

## Configuration files

Xraya writes two copies of the configuration:

| Path | Writer | Purpose |
| --- | --- | --- |
| `~/.local/share/Xraya/config/config.json` | `ConnectionController` | Persistent copy; the previous version is kept as `config.json.bak`. |
| `~/.local/share/Xraya/runtime/config.json` | `XrayProcess` | The file passed to the running core, written atomically with mode `0600`. |

A write failure is reported as `XE-CFG-WRITE-050`:

```bash
df -h ~/.local/share/Xraya
ls -ld ~/.local/share/Xraya ~/.local/share/Xraya/config ~/.local/share/Xraya/runtime
touch ~/.local/share/Xraya/config/.write-test && rm -f ~/.local/share/Xraya/config/.write-test
```

Run the core manually to observe its output:

```bash
/usr/bin/xray run -c ~/.local/share/Xraya/runtime/config.json
```

## Data recovery and reset

Back up the configuration before changing anything:

```bash
tar -czf ~/xraya-backup-$(date +%Y%m%d).tar.gz \
    ~/.local/share/Xraya ~/.config/Xraya
```

Restore a backup by extracting it over the same paths while Xraya is closed.
To start from scratch, move both directories aside and launch the application;
it recreates them with defaults:

```bash
mv ~/.local/share/Xraya ~/.local/share/Xraya.old
mv ~/.config/Xraya ~/.config/Xraya.old
```

`XRAYA_DATA_DIR` relocates the data root, including the configuration
directory, which is useful for isolated profiles and automated runs.

## Error codes

| Code | Layer | Trigger |
| --- | --- | --- |
| `XE-SUB-URL-001` | Subscription | Invalid URL, unsupported scheme, or empty host. |
| `XE-SUB-NET-002` | Subscription | Network error, non-2xx response, or more than five redirects. |
| `XE-SUB-SIZE-003` | Subscription | Response body exceeds 2 MiB. |
| `XE-SUB-FMT-004` | Subscription | Body is not base64, not plain share links, and not comment-only text. |
| `XE-SUB-EMPTY-005` | Subscription | Empty or whitespace-only body. |
| `XE-NODE-PROTO-010` | Profile | Protocol or transport unsupported by the kernel. |
| `XE-NODE-FIELD-011` | Profile | Required field missing. |
| `XE-NODE-VALUE-012` | Profile | Field value out of range or inconsistent. |
| `XE-CORE-NOPATH-020` | Core | No core path configured. |
| `XE-CORE-MISSING-021` | Core | Core binary missing or not executable. |
| `XE-CORE-START-023` | Core | Validation failed, startup timeout, or unexpected exit. |
| `XE-CORE-PORT-024` | Core | No free local port in the configured range. |
| `XE-CONN-BUSY-031` | State machine | A connection transition is already in progress; the request is ignored. |
| `XE-CONN-NODE-GONE-032` | State machine | The selected profile no longer exists. |
| `XE-CONN-NODE-DISABLED-033` | State machine | The selected profile is not kernel-supported. |
| `XE-CFG-WRITE-050` | Filesystem | The configuration file cannot be written. |

`XE-CONN-BUSY-031` is not a failure. Xraya serializes connection transitions;
a repeated request during `Connecting`, `Connected` or `Disconnecting` is
discarded by design.

## Reference

Paths:

| Item | Path |
| --- | --- |
| Profiles and subscriptions | `~/.local/share/Xraya/profiles.json` |
| Settings | `~/.config/Xraya/settings.json` |
| Persistent configuration | `~/.local/share/Xraya/config/config.json` |
| Previous configuration | `~/.local/share/Xraya/config/config.json.bak` |
| Runtime configuration | `~/.local/share/Xraya/runtime/config.json` |
| Instance lock | `~/.local/share/Xraya/runtime/xraya.lock` |
| Core PID | `~/.local/share/Xraya/runtime/xray.pid` |
| Application log | `~/.local/share/Xraya/logs/app-YYYYMMDD.log` |
| Quarantined corrupt files | `~/.local/share/Xraya/*.corrupt-<timestamp>` |

Limits and timeouts:

| Setting | Value |
| --- | --- |
| Subscription fetch timeout | 15000 ms |
| Subscription body limit | 2 MiB |
| Redirect limit | 5 |
| Default SOCKS / HTTP / API ports | 10808 / 10809 / 10085 |
| Local port attempts | 20 |
| Core validation timeout | 8000 ms |
| Core readiness timeout | 10000 ms |
| Graceful stop | `SIGTERM` for 2000 ms, then `SIGKILL` for 1000 ms |
| Subscriptions / profiles | 50 / 2000 |
| Log view / log file size | 5000 lines / 5 MiB x 3 files |

See [ARCHITECTURE.md](ARCHITECTURE.md) for module boundaries and
[tests/README.md](../tests/README.md) for test instructions.
