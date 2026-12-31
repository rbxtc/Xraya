# Traffic Capture Mode Contract (CaptureMode)

Status is the implementation contract. Keep this document and the code aligned
when changing capture behavior. Tests must verify the resulting lifecycle and
public Xray JSON schema.

Scope: `src/support/CaptureMode.*`, `src/support/CaptureRules.*`, `helper/`,
`packaging/`, `scripts/install-capture-helper.sh`, `src/xray/ConfigBuilder.*`,
`src/core/Settings.*`, `src/core/ConnectionController.*`, `src/SettingsPage.*`,
`src/MainWindow.*`, `tests/`.

Non-goals: Windows/macOS capture; complex IPv6 topologies outside TUN (such as NDP proxying); changes to routing-rule semantics.

---

## 0. Parameter Quick Reference (Implementers: Read This Table First)

| Item | Value | Description |
| --- | --- | --- |
| Mode values | `LocalOnly=0`, `SystemProxy=1`, `Tun=2`, `Tproxy=3`, `Redirect=4` | Same values as `BuildOptions::captureMode` and `settings.json:captureMode` |
| Bypass mark (`mark`) | `0x1f3a` = 7994 | Written to `streamSettings.sockopt.mark` for every outbound that establishes a connection; the firewall/policy routing uses the **same constant** for bypass |
| TPROXY routing mark (`tproxyMark`) | `0x1f3b` = 7995 | Used **only** for `--tproxy-mark` and `ip rule fwmark`; must != the bypass mark (see §4.1) |
| Policy routing table | `7994` | `ip rule ... lookup 7994` + `ip route add local ... table 7994` |
| Default transparent port | `0` = automatic = `httpPort + 1` = `10810` | Explicit value in `1..65535`; must not conflict with socks/http/api |
| TUN device | `xraya-tun`, MTU `1500` | Created by xray `autoRoute`; CaptureMode does not create the interface |
| TUN gateway | `["198.18.0.1/15"]` (**string array**) | Writing a string is rejected by the kernel; see §3.5 |
| Helper socket | `/run/xraya/capture.sock` | `root:wheel`, `0660`, systemd socket activation |
| Helper state file | `/run/xraya/capture-state.json` | root 0600, tmpfs, automatically cleared on reboot |
| Helper runtime configuration | `/run/xraya/xray-config.json` | root 0600, written by helper, read by xray |
| nft table | `inet xray_capture` | Dedicated table; `destroy table` removes it atomically |
| iptables chains | `XRAYA_TPROXY` / `XRAYA_TPROXY_OUT` / `XRAYA_REDIRECT` / `XRAYA_REJECT` | Dedicated chains; only the helper's own chains are modified |
| systemd units | `xraya-captured.socket` + `xraya-captured.service` | See §2.3 |
| Build error code | `XE-CORE-CAPTURE-026` | Invalid mode/port/mark/TUN field |
| Runtime error codes | `XE-CAPTURE-*` (060…067) | See §7.3 |
| Settings keys | `captureMode`, `capturePort` (settings.json) | Migration in §8.3 |
| xray binary | `Options::xrayPath` (required for enable) | Helper validates it per §2.5.1 before supervising it |
| REDIRECT UDP default | Reject IPv6 UDP, UDP/53, UDP/853, UDP/443 | fail-closed; excluded sets remain allowed; see §4.5 |

---

## 1. Semantics, State Machine, and Lifecycle Order of the Five Modes

### 1.1 Semantics and Values

| Value | Enum | User-visible name (Settings/tray must match verbatim) | Inbound composition | Outbound mark | Who installs rules | Routing/DNS |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | `LocalOnly` | "Off (local ports only)" (localized UI label) | socks + http (+ api) | Not injected | None | System unchanged |
| 1 | `SystemProxy` | "System proxy (HTTP/SOCKS pointing to localhost)" (localized UI label) | socks + http (+ api) | Not injected | None | System unchanged |
| 2 | `Tun` | "TUN virtual adapter (global capture)" (localized UI label) | socks + http (+ api) + `tun` | Not injected (`autoOutboundsInterface` handles bypass) | **xray itself** (`autoRoute`) | xray internal capture, including DNS |
| 3 | `Tproxy` | "TPROXY transparent proxy (TCP+UDP)" (localized UI label) | socks + http (+ api) + `dokodemo-door` (tproxy) | All outbounds get `mark` | helper (nft/iptables + ip rule) | Helper handles policy routing only; the xray `dns` section handles DNS |
| 4 | `Redirect` | "REDIRECT transparent proxy (TCP only)" (localized UI label) | socks + http (+ api) + `dokodemo-door` (redirect) | All outbounds get `mark` | helper (nft/iptables) | No policy routing; the xray `dns` section handles DNS |

**Hard rules**

- Modes 2/3/4 **must** retain the socks + http inbounds: if privilege escalation fails,
  the user cancels authorization, or rule installation fails, the local ports remain a usable
  proxy entry point; "capture failure means loss of network connectivity" is not allowed.
- Modes 0/1 generate **identical** configurations (`captureMode=1` is only UI/persistence semantics and does not change the JSON).
- `SystemProxy` is **mutually exclusive** with `Tproxy`/`Redirect`/`Tun`: before entering 2/3/4,
  `SystemProxy::disable()` must be called first; otherwise a double-layer hijack occurs
  ("system proxy points to 10809 + transparent proxy captures 10809 again")
  (see §1.7).

### 1.2 State Machine

`CaptureMode::State` has five states, with the following as the only legal transitions:

```text
                 enableAsync()
  Disconnected ───────────────▶ Preparing ──success──▶ Active
       ▲                          │                    │
       │                          │failure             │ disableAsync() / peer EOF / heartbeat timeout
       │                          ▼                    ▼
       └──────── cleanup complete ── Failed ◀─────── Stopping
```

| State | Meaning | Allowed operations | UI behavior |
| --- | --- | --- | --- |
| `Disconnected` | No capture rules; helper is not supervising xray | enable/cleanup | All 5 tray items are clickable |
| `Preparing` | enable has been sent; rules/kernel are not ready yet | disable only (cancel) | All 5 tray items disabled; localized UI status label ("Capture preparing…") |
| `Active` | Rules installed + xray supervised by helper and ready | disable | Localized UI status label ("Captured (mode name + port)") |
| `Stopping` | disable/rollback has been sent | wait only | All 5 tray items disabled; localized UI status label ("Revoking capture…") |
| `Failed` | Failure, and **already rolled back** (no residual rules) | enable (retry)/cleanup | Status text includes the error code and Chinese reason |

Invariants:

1. `Active` must satisfy both "rules exist" and "the xray process is alive and its port is connectable".
2. `Failed` **must not** leave residual rules; if rollback fails, enter `Failed` and set the state file
   `dirty=true`, with `lastErrorCode = RollbackFailed`; §6's idempotent cleanup is the fallback.
3. At most one in-flight request is allowed at any time (`E-BUSY`, see §2.6).
4. A repeated enable during `Preparing`/`Stopping` returns `E-BUSY` immediately and is not queued.

### 1.3 Enable Sequence (`enableAsync`, per mode)

Step 0 for all modes: **idempotent pre-cleanup** — if the state file has `active=true` or residual objects exist,
run the §5.6 uninstall sequence first (on failure, abort with `RollbackFailed`).

**Mode 2 (TUN)**: no privilege-requiring rules, but xray **must** be supervised by the helper (creating the TUN device requires root).

```text
1. Capability probe: isLinuxPlatform() && helperInstalled() && helperSocketPresent() && /dev/net/tun exists
2. Validate Options (tunDevice is valid and unused, capturePort must be 0, xrayPath is non-empty and canonicalizable)
3. ConfigBuilder::build() generates a config with a tun inbound (§3.2) → write /run/xraya/xray-config.json
4. xray -test -c pre-validation (failure → E-CORE, no side effects)
5. Start xray child process; poll until socksPort is connectable (≤10s) → coreReady
6. Write state file active=true / mode=tun / backend=none / objects=[]
```

**Mode 3 (TPROXY)**:

```text
1. Capability probe: helper available + nft or iptables exists
2. Validate Options (capturePort, mark, tproxyMark, routeTable, excludeCidrs, xrayPath)
3. ConfigBuilder::build() generates a config with a tproxy inbound (§3.3),
   and injects streamSettings.sockopt.mark = mark into every outbound that establishes a connection
4. Helper-side assertions: no settings.tproxy in config; inbound sockopt.tproxy=="tproxy";
   inbound.settings.network=="tcp,udp"; inbound.settings.followRedirect==true
5. Validate xrayPath, validate the generated configuration and start the Xray child
6. Wait for all required local listeners and verify the original authenticated client is still alive
7. Persist an installing state with active=false, dirty=true and rulesMayExist=true
8. Validate and apply the rule text with nft -c/-f, or install the dedicated iptables chains
9. For TPROXY, install policy routing using the configured tproxyMark, bypass mark and route table
10. Dispatch pending EOF and process-exit events, then recheck the original client, process and capture listener
11. Persist active=true and return success only after all preceding steps succeed
```

**Mode 4 (REDIRECT)** follows mode 3 and skips policy routing in step 9,
and the rule text follows §5.3 (`network:"tcp"`, `followRedirect:true`, `sockopt.tproxy:"redirect"`).

**Failure rollback (must run if any step fails)**:

```text
a. If the xray child process has started → SIGTERM; if still alive after 2s → SIGKILL (stop the process first to prevent direct traffic leaks when rules are removed)
b. Remove policy routing (ip rule del / delete only the helper's own local routes, never flush an entire table)
c. Delete the nft table (destroy table inet xray_capture) or delete the helper's own iptables chains and jumps
d. Delete /run/xraya/xray-config.json
e. State file: delete on success; on failure set dirty=true and retain objects for the next cleanup
f. Enter Failed and emit enableFinished(id, mode, errorCode, message)
```

The order is not interchangeable: **stop the process first, then remove rules**. The reverse order leaves a window
where rules have been removed while xray is still listening and traffic goes direct; worse, in TUN mode the reverse
order leaves an orphaned tun device.

The persisted rulesMayExist field distinguishes pre-install failures from
partially applied rules. TUN leaves it false. Older state files without the
field default to true for conservative cleanup. A failed rollback keeps dirty
state and its recovery information. A failed bye request returns E-ROLLBACK,
keeps the client connected and allows a later retry. Peer EOF during startup
retains transaction ownership until rollback completes. The helper queues
request handling after the socket read notification and checks that the
original socket still owns the session. This lets a nested readiness loop
process EOF without destroying a socket inside its own read notification.

### 1.4 Switch Sequence (Mode A → Mode B)

```text
1. state = Stopping
2. disableAsync(): stop xray → remove rules → remove policy routing → delete state file
3. If SystemProxy is active → SystemProxy::disable() (must complete; on failure, abort the switch and keep A's availability note)
4. Re-run ConfigBuilder::build() with the new mode's Options (capturePort may change; see §3.7)
5. enableAsync(B)
6. If B fails: do not fall back to A's capture (A's rules were removed), but socks/http remain available;
   UI displays the localized message meaning "Capture failed; fell back to local ports only" and writes captureMode back to 0
```

**Forbidden**: installing B's rules before A's rules have been fully removed (this causes nft table
overwrites + stacked iptables chains + duplicate `ip rule` entries).

### 1.5 Disconnect Sequence (`disableAsync`)

```text
1. state = Stopping
2. Stop the helper-supervised xray (SIGTERM → 2s → SIGKILL), wait for EOF/`coreExited`
3. Remove policy routing (TPROXY only): ip rule del fwmark tproxyMark lookup 7994
                                       ip rule del fwmark mark lookup main
                                       delete only the helper's own local 0.0.0.0/0 and ::/0 routes (never flush an entire table)
4. Delete the nft table / delete iptables jumps and the helper's own chains
5. Delete the state file and runtime configuration
6. If SystemProxy was disabled as part of this mode → do not restore it automatically (restore only when the user explicitly selects system proxy)
7. state = Disconnected, emit disableFinished(id, 0, "")
```

`disableAsync` is **idempotent**: when there are no rules, it goes directly to `Disconnected` + success callback.

### 1.6 Wiring Contract with `ConnectionController`

| Scenario | Behavior |
| --- | --- |
| `captureMode ∈ {0,1}` | Keep current behavior: `XrayProcess` runs `xray run -c config.json` directly |
| `captureMode ∈ {2,3,4}` | **Do not** start `XrayProcess`; hand the `build()` result to `CaptureMode::enableAsync()`, and the helper supervises xray |
| Readiness determination | For modes 2/3/4, `Connected` is driven by `CaptureMode::coreReady`, not `XrayProcess::ready` |
| Failure | `enableFinished(errorCode != 0)` → `ConnectionController::fail(code, message)`, state `Failed`; **must not** falsely report `Connected` |
| Disconnect | In modes 2/3/4, `ConnectionController::disconnect()` calls `disableAsync()` and enters `Disconnected` only after `disableFinished` |
| Node switch | Same as §1.4: first `disableAsync`, then `enableAsync` with the new configuration (the helper replaces the xray configuration as a whole) |
| Application exit | `shutdownForExit()` → `CaptureMode::shutdown()` (synchronous wait ≤3s) → if it times out, the helper's heartbeat timeout performs rollback automatically (§2.7) |

`ConnectionController` must add three read-only accessors: `captureMode()`, `capturePort()` (effective value),
and `captureState()`, for `MainWindow` to render status and tray checkmarks.

### 1.7 Mutual Exclusion Between System Proxy and Transparent Proxy (Prevent Stacking)

| Current | Target | Required behavior |
| --- | --- | --- |
| SystemProxy active | Select 2/3/4 | Call `SystemProxy::disable()` first; continue only on success; on failure show a dialog and revert the selection |
| 2/3/4 active | Select 1 | Call `disableAsync()` first; after success call `SystemProxy::enable()` |
| 2/3/4 active | Select 0 | Call only `disableAsync()`, without touching system proxy (the user may have enabled it manually) |
| 2/3/4 active | Connect/disconnect | **Forbid** automatic system proxy: the
`systemProxyAuto()` branch in `onConnectionStateChanged` must include the `captureMode() ∈ {0,1}` precondition |

Acceptance: every hit from `grep -n "systemProxyAuto" src/MainWindow.cpp` must show the precondition above.

---

## 2. Privilege Model (Option A): Controlled Root Helper

### 2.1 Components and Boundaries

```text
┌──────────────────────────┐        Unix socket (JSON Lines)        ┌─────────────────────────────┐
│ Xraya (normal user, GUI) │◀──────────────────────────────────────▶│ xraya-captured (root)       │
│  CaptureMode (QLocalSocket)│   /run/xraya/capture.sock  root:wheel  │  QLocalServer + SO_PEERCRED │
│  ConfigBuilder (pure fns) │        0660, socket activation         │  execute nft/iptables/ip     │
└──────────────────────────┘                                        │  supervise xray child        │
                                                                    └─────────────────────────────┘
```

Boundary iron rules:

1. **The GUI process never escalates privileges**: no `pkexec`, no `execve` of any root tool, no writes to `/etc`, and no writes outside `/run/xraya`.
2. **Rule generation is pure**: `CaptureRules` only produces argv / nft text and never executes it; it can be reused and unit-tested in both the GUI process and the helper.
3. **Execution happens only in the helper**: the helper is the only process with `CAP_NET_ADMIN`.
4. **xray process ownership**: under modes 2/3/4, xray is a child process of the helper; the helper must handle it before exiting (§2.7).
5. **Configuration content is validated by the helper before writing to disk**: the GUI sends JSON; the helper validates structure/port/mark consistency, writes
   `/run/xraya/xray-config.json` (0600 root), and passes only that path to xray. The GUI cannot specify an arbitrary path.

### 2.2 Installation Layout

| Path | Permissions | Content |
| --- | --- | --- |
| `/usr/local/libexec/xraya-capture-helper` | `0755 root:root` | helper executable |
| `/etc/systemd/system/xraya-captured.socket` | `0644` | socket unit |
| `/etc/systemd/system/xraya-captured.service` | `0644` | service unit |
| `/usr/share/polkit-1/actions/org.xraya.capture.policy` | `0644` | Polkit action definition |
| `/etc/polkit-1/rules.d/49-xraya-capture.rules` | `0644` | wheel-group allow rule (JS) |
| `/etc/tmpfiles.d/xraya-capture.conf` | `0644` | creates `/run/xraya` (`0750 root:wheel`) |
| `/run/xraya/` | `0750 root:wheel` | socket + state + runtime configuration (tmpfs) |
| `/usr/local/share/xraya-capture/version` | `0644` | version number for GUI comparison |

`/run/xraya` must be `root:wheel 0750`: the socket itself is `0660` and allows only the wheel group; the directory permissions are the second gate.

### 2.3 systemd Units

`/etc/systemd/system/xraya-captured.socket`

```ini
[Unit]
Description=Xraya privileged capture helper socket
Documentation=man:xraya-capture-helper(8)
PartOf=xraya-captured.service

[Socket]
ListenStream=/run/xraya/capture.sock
SocketUser=root
SocketGroup=wheel
SocketMode=0660
DirectoryMode=0750
RemoveOnStop=yes
Backlog=4
PassCredentials=yes

[Install]
WantedBy=sockets.target
```

The **group ownership** of `/run/xraya` (`root:wheel 0750`) **must not** be handed to systemd's
`RuntimeDirectory=`/`DirectoryMode=`: they can set only owner and mode, not group, and
`RuntimeDirectory=` **recursively deletes** the directory when the service stops (including the socket node),
conflicting with `RemoveOnStop=yes`. Therefore the directory is created by tmpfiles, and systemd manages only the socket node:

`/etc/tmpfiles.d/xraya-capture.conf`

```ini
d /run/xraya 0750 root wheel -
```

The installation script must run `systemd-tmpfiles --create /etc/tmpfiles.d/xraya-capture.conf`
(`/run` is tmpfs, so the directory must be recreated after reboot; it must already exist with the correct group before socket activation).

`/etc/systemd/system/xraya-captured.service`

```ini
[Unit]
Description=Xraya privileged capture helper (TUN / TPROXY / REDIRECT)
Requires=xraya-captured.socket
After=network-pre.target
Before=network.target

[Service]
Type=simple
ExecStart=/usr/local/libexec/xraya-capture-helper --socket /run/xraya/capture.sock --state /run/xraya/capture-state.json
Restart=on-failure
RestartSec=1s
TimeoutStopSec=10s
KillMode=mixed
# -- Minimal privileges --
User=root
Group=root
CapabilityBoundingSet=CAP_NET_ADMIN CAP_NET_RAW CAP_NET_BIND_SERVICE CAP_KILL
NoNewPrivileges=yes
ProtectSystem=strict
ProtectHome=yes
PrivateTmp=yes
PrivateDevices=no
ProtectKernelTunables=no
ProtectKernelModules=no
ProtectControlGroups=yes
RestrictAddressFamilies=AF_UNIX AF_INET AF_INET6 AF_NETLINK
RestrictNamespaces=yes
LockPersonality=yes
MemoryDenyWriteExecute=yes
SystemCallArchitectures=native
SystemCallFilter=@system-service
ReadWritePaths=/run/xraya
UMask=0077

[Install]
WantedBy=multi-user.target
```

Notes:

- `ProtectKernelTunables=no` and `ProtectKernelModules=no` are **required**: TUN mode needs
  `ioctl(TUNSETIFF)`; if TPROXY needs `ip_forward`, it also relies on kernel tunables.
- **Do not** set `RuntimeDirectory=` in the service: it recursively deletes `/run/xraya`
  on stop (including the socket and state file), conflicting with `RemoveOnStop=yes` and §6's crash-cleanup semantics.
- Do not set `AmbientCapabilities=` (root already has all capabilities; setting it empty is meaningless).
- `RestrictNamespaces=yes` restricts only the helper itself; it modifies rules through `nft`/`iptables`/`ip` child processes and does not create namespaces.
- `Type=simple` + `Restart=on-failure`: after the helper is killed, systemd starts it again, and startup first performs §6.2 cleanup.
- socket activation lets the GUI avoid `systemctl start` (avoiding an extra Polkit interaction); the first connection starts it automatically.
- The helper must recognize the systemd-provided `LISTEN_PID` / `LISTEN_FDS` and **take over fd 3 directly** (it must not
  replace the systemd-created socket via `unlink`+rebind; otherwise the first connection lands on the old inode
  and times out). Only a manual non-socket-activation start creates the node from `--socket`.
- When the helper adopts a systemd socket fd, it must also preserve the socket **pathname** on idle/normal exit.
  Qt's `QLocalServer` destructor unlinks the pathname associated with an adopted fd; the helper therefore detaches its
  listener wrapper for the remaining process lifetime so the still-active `xraya-captured.socket` unit keeps a reachable
  node for the next activation. The process exit closes only the helper's duplicate fd.
- `PassCredentials=yes` only allows clients to attach credentials via `SO_PASSCRED`; **authoritative credentials still come from
  `SO_PEERCRED`** (§2.5), and credentials sent with messages are not trusted.

The inherited systemd listener is observed with QSocketNotifier. Accepted
connections are owned by QLocalSocket. Closing the helper releases its inherited
descriptor without unlinking the systemd socket path or changing its inode.

### 2.4 Polkit

`/usr/share/polkit-1/actions/org.xraya.capture.policy`

```xml
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE policyconfig PUBLIC "-//freedesktop//DTD PolicyKit Policy Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/PolicyKit/1/policyconfig.dtd">
<policyconfig>
  <vendor>Xraya</vendor>
  <vendor_url>https://example.invalid/xraya</vendor_url>

  <action id="org.xraya.capture.install">
    <description>Install or upgrade the Xraya traffic capture helper</description>
    <description xml:lang="zh_CN">Install or upgrade the Xraya traffic capture helper</description>
    <message>After installation, members of the wheel group can enable TUN / TPROXY / REDIRECT capture without entering a password.</message>
    <defaults>
      <allow_any>no</allow_any>
      <allow_inactive>no</allow_inactive>
      <allow_active>auth_admin_keep</allow_active>
    </defaults>
  </action>

  <action id="org.xraya.capture.manage">
    <description>Manage start/stop of Xraya capture units</description>
    <defaults>
      <allow_any>no</allow_any>
      <allow_inactive>no</allow_inactive>
      <allow_active>auth_admin</allow_active>
    </defaults>
  </action>
</policyconfig>
```

`/etc/polkit-1/rules.d/49-xraya-capture.rules`

```js
// Allow only local active sessions in the wheel group, and only for xraya's own units and install action.
polkit.addRule(function(action, subject) {
    if (!subject.isInGroup("wheel") || !subject.local || !subject.active) {
        return null;
    }
    if (action.id === "org.xraya.capture.install") {
        return polkit.Result.YES;
    }
    if (action.id === "org.xraya.capture.manage" ||
        action.id === "org.freedesktop.systemd1.manage-units") {
        var unit = action.lookup("unit");
        if (unit && unit.indexOf("xraya-captured") === 0) {
            return polkit.Result.YES;
        }
    }
    return null;
});
```

Polkit's role (must be documented in implementation comments to avoid over-engineering):

- **Install time** (`pkexec scripts/install-capture-helper.sh`) and **unit start/stop** are gated by Polkit.
- **Runtime** authorization is determined by socket permissions + `SO_PEERCRED` (§2.5); the helper **does not** rely on Polkit
  runtime queries (avoiding a polkit-gobject dependency and D-Bus round-trip timeouts).

### 2.5 SO_PEERCRED Peer Verification

After `newConnection()`, the helper completes the following **before processing the first message**:

```text
1. getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &ucred)
2. pid = ucred.pid; uid = ucred.uid; gid = ucred.gid
3. Rejection conditions (any match → send {"ok":false,"error":{"code":"E-PEER"}} then close immediately):
   a. uid == 0                      → root client not allowed (helper serves desktop users only)
   b. gid != wheel_gid && neither the uid's primary group nor supplementary groups include wheel → E-PEER-GROUP
   c. pid <= 0 or kill(pid, 0) == -1 → client is dead → E-PEER-DEAD
   d. An active client already exists → E-BUSY (single-client model)
4. Record peerPid for the liveness recheck in §2.7 (kill(peerPid,0))
5. Once accepted, protocol frames may be processed; the client may send hello to query helperVersion/current state (the GUI's enable/disable/cleanup can be sent directly without a mandatory extra handshake)
```

The group check must use `getgrouplist(user, gid, ...)` to obtain the **full** group list; it must not inspect only `ucred.gid`:
wheel is usually present in the desktop user's supplementary groups, while the primary group is typically the same-named user group.

Additional requirements:

- `SO_PEERCRED` is captured only at `connect(2)` time and cannot defend against other processes with the same uid; therefore the single-client model +
  `peerPid` liveness recheck are necessary (not optional).
- Do not accept credentials passed via `SCM_CREDENTIALS` (to prevent spoofing); trust only `SO_PEERCRED`.
- Do not accept abstract-namespace sockets (`@` prefix): must use a filesystem path for permission confinement.

### 2.5.1 `xrayPath` Trust Validation (enforced by the helper)

The helper **supervises the xray child process as root**, so `xrayPath` is part of the privilege-escalation surface:
a writable binary path is equivalent to arbitrary code execution. Validation must complete **before any process is created**;
if any check fails, reject without **writing to disk, modifying rules, or starting a process**.

| Order | Validation | Failure code |
| --- | --- | --- |
| 1 | Non-empty absolute path starting with `/` (reject relative paths, `~`, and strings containing `\0`) | `E-PARAM` |
| 2 | Path exists and is a regular file (reject directories, FIFOs, device nodes) | `E-CORE` |
| 3 | `lstat` confirms it is **not itself a symlink**; reject symlinks outright (do not resolve and allow) | `E-PARAM` |
| 4 | After `realpath()` canonicalization, the parent directory must be under the whitelist: `/usr/bin/`, `/usr/local/bin/`, `/usr/local/libexec/`, `/opt/xraya/bin/` (prefix match including the trailing `/`, preventing `/usr/bin-evil/`) | `E-PARAM` |
| 5 | `st_uid == 0 && st_gid == 0` (owned by root:root) | `E-PARAM` |
| 6 | `st_mode & 022 == 0` (group/world **not writable**; any 0666 xray is rejected) | `E-PARAM` |
| 7 | `access(X_OK)` succeeds | `E-PARAM` |
| 8 | After opening, `fstat` matches the earlier `lstat` for `st_dev`/`st_ino` (**TOCTOU protection**: replacement between validation and `execve`) | `E-PARAM` |
| 9 | The helper retains the validated fd; both `xray -test` and `xray run` execute only `/proc/self/fd/<fd>` (bound to the original inode); re-resolution by a replaceable path is forbidden | — |

Additional rules:

- The directory whitelist in item 4 is a **compile-time constant** and must not be extensible via IPC or configuration files.
- Items 8/9 are mandatory: merely "validate the path string → then execve that string" leaves a
  TOCTOU window (an attacker uses `rename` to swap the binary between the two calls).
- The helper records `xrayPath` and `st_dev:st_ino:st_mtime` in the state file; during restart cleanup, if the
  binary has changed (upgrade/replacement), it is used only for logging and does not affect cleanup (cleanup does not depend on the xray binary).
- GUI-side `ConnectionController` must pass the result of resolving `Settings::corePath()` through `QFileInfo::canonicalFilePath()`;
  if canonical is empty (does not exist), fail **locally** as `CoreFailed`,
  avoiding an unnecessary IPC round trip.
- Unit-test requirements: a fake xray under `/tmp`, a symlink, 0666 permissions, non-root ownership, and a non-whitelisted directory
  must each produce the corresponding error code from the table above (in addition to the AC-UI cases in §8.4, t6 must cover these).

### 2.6 IPC Protocol

**Frame format**: JSON Lines (UTF-8, one JSON object per line, terminated by `\n`), single line ≤ 64 KiB;
if exceeded, return `E-PROTO` and disconnect.

Before sending any lifecycle request, the GUI performs a `hello` handshake on a newly connected socket.
The helper's `hello` response must include `v` (`CaptureMode::kProtocolVersion`) and `helperVersion`
(`XRAYA_VERSION`); `CaptureMode` rejects protocol/version mismatches or missing metadata with `ProtocolError`
and an actionable diagnostic, without forwarding the pending request. The `hello` and `status` responses also
include `dirty`, `active`, `state`, `mode`, `capturePort`, `backend`, and `lastError`; `CaptureMode` exposes the
latest snapshot through `helperStatus()`, `helperDirty()`, `helperVersion()`, and `helperStatusChanged()`.

**Client → helper**

| Field | Type | Required | Description |
| --- | --- | --- | --- |
| `v` | int | yes | Protocol version, currently `1`; mismatch → `E-PROTO` |
| `id` | int | yes | Request sequence number, monotonically increasing; responses must echo the same value |
| `op` | string | yes | `hello` / `enable` / `disable` / `cleanup` / `status` / `ping` / `bye` |
| `mode` | int | required for enable | 2/3/4; 0/1 are handled locally by the GUI; if received by helper → `E-PARAM` |
| `capturePort` | int | required for enable | `1..65535`; 0 means helper chooses automatically (same algorithm as GUI) |
| `mark` | int | required for enable | Fixed `7994` (helper rejects custom values; consistent with outbound `sockopt.mark`, rule bypass, and stateless cleanup) |
| `tproxyMark` | int | required for TPROXY | Fixed `7995` (helper rejects custom values to prevent drift from anti-loop rules) |
| `routeTable` | int | required for TPROXY | Fixed `7994` (helper rejects arbitrary table numbers to avoid cleaning up user routing tables) |
| `socksPort` / `httpPort` / `apiPort` | int | yes | Used for port-conflict checks and rule exclusions |
| `tunDevice` | string | required for TUN | `^[A-Za-z0-9_.-]{1,15}$`, and must not be `.` / `..` |
| `tunMtu` | int | required for TUN | `576..9000` |
| `tunGateway` | string | required for TUN | Valid IPv4/IPv6 CIDR or address literal; written as a string array element in JSON |
| `tunAutoSystemRoutingTable` | string[] | required for TUN | Non-empty; every element is a valid IPv4/IPv6 CIDR or address literal |
| `tunOutboundsInterface` | string | required for TUN | `auto` or `^[A-Za-z0-9_.-]{1,15}$` |
| `excludeCidrs` | string[] | no | Additional excluded networks (proxy server IPs, etc.); elements must pass CIDR syntax validation |
| `config` | object | required for enable | Complete xray configuration (validated by helper before writing to disk) |
| `xrayPath` | string | required for enable | **Absolute path** to the xray executable; helper must complete §2.5.1 trust validation before allowing supervision |
| `backend` | string | no | `auto` (default) / `nft` / `iptables` |
| `clientPid` | int | yes | For logging only; authoritative pid comes from `SO_PEERCRED` |

**helper → client**

| Field | Type | Description |
| --- | --- | --- |
| `id` | int | Corresponds to the request; event messages use `id: 0` |
| `ok` | bool | Whether the request succeeded |
| `error.code` | string | `E-*`, see table below |
| `error.message` | string | Human-readable reason in Chinese (passed directly to logs and UI) |
| `error.detail` | string | Raw tool stderr summary (≤2 KiB, redacted) |
| `state` | string | `disconnected` / `preparing` / `active` / `stopping` / `failed` |
| `mode` | int | Currently effective mode |
| `capturePort` | int | Effective port |
| `backend` | string | `none` / `nft` / `iptables` (**never write `auto`**; what is written to disk must be the resolved result) |
| `objects` | string[] | List of installed objects (`nft:inet xray_capture`, `ipt:mangle:XRAYA_TPROXY`, `iprule:7995@7994`) |
| `corePid` | int | Helper-supervised xray pid (0 means none) |
| `v` / `helperVersion` | int / string | Protocol and helper build versions (required on `hello`) |
| `dirty` / `active` | bool | Residual-state flag and effective active flag reported by `hello` / `status` |
| `lastError` | string | Most recent `E-*` retained in the helper state |
| `event` | string | Event messages only: `ready` / `state` / `log` / `coreExited` / `rollback` |

**Error codes (IPC layer, `error.code`)**

| Code | Trigger | GUI mapping |
| --- | --- | --- |
| `E-PEER` / `E-PEER-GROUP` / `E-PEER-DEAD` | §2.5 validation failure | `PeerRejected` |
| `E-PROTO` | Invalid version/frame/JSON, oversized line | `ProtocolError` |
| `E-PARAM` | Missing/out-of-range field, identical marks, port conflict | `InvalidOptions` |
| `E-BUSY` | Existing client or in-flight request | `Busy` |
| `E-TOOL` | None of nft/iptables/ip available | `ToolMissing` |
| `E-RULES` | `nft -c -f` / `iptables-restore --test` pre-validation failure | `RulesRejected` |
| `E-APPLY` | Rule/policy routing application failure | `ApplyFailed` |
| `E-CORE` | Configuration validation failure or xray start/readiness timeout | `CoreFailed` |
| `E-TIMEOUT` | Request timeout or lost heartbeat | `Timeout` |
| `E-ROLLBACK` | Rollback failure (residue remains) | `RollbackFailed` |
| `E-STATE` | State file read/write failure | `StateFailed` |
| `E-DENIED` | Install-time Polkit denial | `Denied` |
| `E-INTERNAL` | Other (including uncaught exceptions) | `Internal` |

**Timeouts and heartbeats**

| Item | Value | Behavior |
| --- | --- | --- |
| Per-request timeout (`status`/`ping`/`disable`/`cleanup`) | 15 s | Client returns `E-TIMEOUT` and treats the helper as unavailable |
| Per-request timeout (`enable`) | 30 s | Same as above; after timeout the client **must** send `cleanup` |
| Handshake timeout (`hello`) | Same as the pending operation (15 s / 30 s enable) | Includes systemd socket-activation startup; timeout closes the socket and reports `Timeout` before sending the pending request |
| Heartbeat interval | 2 s (client sends `{"op":"ping"}`) | If helper misses 3 (6 s), the client is considered disconnected |
| Helper-side loss action | Immediate `rollback` (§2.7) | Does not wait for a request |
| Idle disconnect | Exits after 30 s with no messages and no active state (systemd does not restart; socket remains) | Saves memory |
| `bye` | Sent by client before graceful exit | Successful rollback closes the client. Failure returns E-ROLLBACK and retains the connection for retry. |

### 2.7 Client Crash / EOF → Must Stop xray and Roll Back Atomically

Trigger conditions (any one): `QLocalSocket::disconnected`, EOF read, heartbeat timeout 6 s,
`kill(peerPid, 0)` failure, or disconnection due to a protocol error.

**Mandatory behavior (fixed order)**:

```text
1. Set state to stopping; forbid new enable requests
2. If corePid > 0: send SIGTERM to xray's separate process group → wait ≤2 s → SIGKILL (reap with waitpid to avoid zombies)
3. Remove policy routing: ip rule del fwmark <tproxyMark> lookup <table> (tolerate absence)
                       ip rule del fwmark <mark> lookup main (tolerate absence)
                       ip route del local 0.0.0.0/0 dev lo table <table> (tolerate absence)
                       ip -6 route del local ::/0 dev lo table <table> (tolerate absence)
4. Delete rules: nft destroy table inet xray_capture; or iptables per-chain -D/-F/-X
5. Delete /run/xraya/xray-config.json
6. State file: all succeeded → delete; any step failed → retain with dirty=true + lastError=E-ROLLBACK
7. Emit log event {"event":"rollback","ok":<bool>}; state=disconnected
8. Close the connection; if no new client arrives within 30 s → helper exits
```

Exact meaning of "atomic" (document in implementation comments):

- **nft backend**: `destroy table` + table creation complete in **the same `nft -f` transaction**; the kernel side is all-or-nothing.
- **iptables backend**: not transactional, so use the three-phase approach "stop process first → remove rules one by one → set dirty on failure",
  and use `dirty` as a mandatory cleanup signal on the next startup (§6); a state that "looks normal but has residual rules" is not allowed.
- **No path may allow**: rules present with xray absent (traffic black hole); or xray present and rules removed while state remains active
  (GUI falsely reports capture success).

### 2.8 One-Click Install Script `scripts/install-capture-helper.sh`

Responsibilities: install the binary, units, and Polkit files; create the directory; start the socket; and run self-checks; supports `--uninstall` and `--status`.

```bash
#!/usr/bin/env bash
set -euo pipefail

PREFIX="${PREFIX:-/usr/local}"
LIBEXEC="$PREFIX/libexec"
UNIT_DIR="/etc/systemd/system"
POLICY_DIR="/usr/share/polkit-1/actions"
RULES_DIR="/etc/polkit-1/rules.d"
TMPFILES_DIR="/etc/tmpfiles.d"
HELPER="$LIBEXEC/xraya-capture-helper"
REPO_ROOT="$(cd -- "$(dirname -- "$0")/.." && pwd)"
SRC_HELPER="${SRC_HELPER:-$REPO_ROOT/build/xraya_capture_helper}"
SRC_PKG="${SRC_PKG:-$REPO_ROOT/packaging}"

require_root() { [ "$(id -u)" -eq 0 ] || { echo "Please run as root (sudo $0)" >&2; exit 1; }; }

preflight() {
  command -v systemctl >/dev/null || { echo "Missing systemd" >&2; exit 1; }
  command -v systemd-tmpfiles >/dev/null || { echo "Missing systemd-tmpfiles" >&2; exit 1; }
  getent group wheel >/dev/null || { echo "Missing wheel group (on this distribution, use the sudo group and update the units/Polkit accordingly)" >&2; exit 1; }
  [ -x "$SRC_HELPER" ] || { echo "Helper executable not found: $SRC_HELPER (build first)" >&2; exit 1; }
  if ! command -v nft >/dev/null && ! command -v iptables >/dev/null; then
    echo "Either nft or iptables is required" >&2; exit 1
  fi
}

install_all() {
  install -D -m 0755 -o root -g root "$SRC_HELPER" "$HELPER"
  install -D -m 0644 -o root -g root "$SRC_PKG/xraya-captured.socket"  "$UNIT_DIR/xraya-captured.socket"
  install -D -m 0644 -o root -g root "$SRC_PKG/xraya-captured.service" "$UNIT_DIR/xraya-captured.service"
  install -D -m 0644 -o root -g root "$SRC_PKG/org.xraya.capture.policy" "$POLICY_DIR/org.xraya.capture.policy"
  install -D -m 0644 -o root -g root "$SRC_PKG/49-xraya-capture.rules"  "$RULES_DIR/49-xraya-capture.rules"
  install -D -m 0644 -o root -g root "$SRC_PKG/xraya-capture.conf"      "$TMPFILES_DIR/xraya-capture.conf"
  # /run/xraya must be 0750 root:wheel; tmpfiles is the only mechanism that can set the group (see §2.3)
  systemd-tmpfiles --create "$TMPFILES_DIR/xraya-capture.conf"
  systemctl daemon-reload
  systemctl enable --now xraya-captured.socket
  systemctl is-active --quiet xraya-captured.socket || { echo "socket failed to start" >&2; exit 1; }
  [ -S /run/xraya/capture.sock ] || { echo "socket node did not appear: /run/xraya/capture.sock" >&2; exit 1; }
  "$HELPER" --self-test            # Exit code 0 = all probes present (read-only, modifies no rules)
  echo "Installation complete: $("$HELPER" --version)"
  echo "Tip: add your user to the wheel group and log in again to use TUN / TPROXY / REDIRECT."
}

uninstall_all() {
  "$HELPER" --cleanup-only 2>/dev/null || true      # Remove residual rules first (§6)
  systemctl disable --now xraya-captured.socket 2>/dev/null || true
  systemctl stop xraya-captured.service 2>/dev/null || true
  rm -f "$HELPER" \
        "$UNIT_DIR/xraya-captured.socket" "$UNIT_DIR/xraya-captured.service" \
        "$POLICY_DIR/org.xraya.capture.policy" \
        "$RULES_DIR/49-xraya-capture.rules" \
        "$TMPFILES_DIR/xraya-capture.conf"
  rm -rf /run/xraya
  systemctl daemon-reload
  echo "Uninstalled (if an nft table remains: nft destroy table inet xray_capture)"
}

status_all() {
  systemctl status --no-pager xraya-captured.socket || true
  systemctl status --no-pager xraya-captured.service || true
  if [ -S /run/xraya/capture.sock ]; then ls -l /run/xraya/capture.sock; else echo "No socket"; fi
  nft list table inet xray_capture 2>/dev/null || echo "No nft residue"
  ip rule show | grep -E 'fwmark 0x1f3[ab]' || echo "No policy-routing residue"
}

case "${1:---install}" in
  --install|"") require_root; preflight; install_all ;;
  --uninstall)  require_root; uninstall_all ;;
  --status)     status_all ;;
  *) echo "Usage: $0 [--install|--uninstall|--status]" >&2; exit 2 ;;
esac
```

Constraints:

- The script must be **idempotent**: repeated `--install` overwrites the installation and runs `daemon-reload` without error.
- Uninstall must **clean rules before removing the binary** (otherwise residual rules cannot be cleaned by anyone).
- The script must not write `settings.json` or modify user configuration; it only touches system-side files.
- Every `rm` target must be an absolute-path constant (unvalidated expansion such as `rm -rf "$VAR/"` is forbidden).

### 2.9 Threat Model (Explicitly Rejected Cases)

| Attack | Defense |
| --- | --- |
| Any local user connects to the socket to escalate privileges | `0660 root:wheel` + `SO_PEERCRED` uid/gid validation (§2.5) |
| Forged pid impersonates the GUI | Trust only kernel `SO_PEERCRED`; `clientPid` is log-only |
| GUI passes an arbitrary config file path (symlink/TOCTOU) | The helper itself writes `/run/xraya/xray-config.json` (`O_CREAT|O_EXCL|O_NOFOLLOW`) and accepts no path parameter |
| Malicious config causes the helper to execute commands | The helper executes only **constant** argv (`nft`/`iptables`/`ip`); config is only an input file for xray; `tunDevice` is checked against a whitelist regex |
| Writable/forged `xrayPath` makes the helper execute an arbitrary binary as root | §2.5.1's nine checks: absolute path + non-symlink + canonical parent-directory whitelist + `root:root` + group/world non-writable + executable + `fstat` comparison of `st_dev/st_ino` to prevent TOCTOU + retain fd and execute `/proc/self/fd/<fd>` |
| Replace the binary between validation and execve (TOCTOU) | §2.5.1 items 8/9: `lstat` then `fstat` inode comparison, and execute using the already-open fd |
| Oversized/malformed JSON overwhelms the helper | Single line ≤64 KiB, field whitelist, unknown fields ignored but logged, numeric range validation |
| Rule injection (putting `; rm -rf /` in `excludeCidrs`) | CIDR regex validation `^[0-9a-fA-F:./]{1,64}$` + `nft -c -f` pre-validation |
| Rules remain after the helper is killed | §6 state file + startup cleanup + application-side `cleanupResidualAsync` |
| Double-layer hijack (system proxy + transparent proxy) | §1.7 mutual exclusion |
| Non-wheel users see usable modes | UI-side capability probing + immediate failure on selection with a Chinese-language reason |

---

## 3. Complete JSON Templates for the Three Modes in Xray 26.11.9

The templates below have all been verified against **Xray 26.11.9 (`/usr/bin/xray -test`)** (see §3.8 and Appendix A).
The templates use a "vless + reality node" as an example; for other protocols, replace only `outbounds[0]` and keep the rest of the structure unchanged.

### 3.1 Common Skeleton (shared by all three modes)

```jsonc
{
  "log": { "loglevel": "warning", "access": "none" },
  "api":   { "tag": "api", "services": ["HandlerService", "StatsService"] },
  "stats": {},
  "policy": { "system": {
      "statsInboundUplink": true, "statsInboundDownlink": true,
      "statsOutboundUplink": true, "statsOutboundDownlink": true } },
  "inbounds": [ /* socks, http, [api-in], [mode-specific inbound] */ ],
  "outbounds": [ /* proxy, direct, block */ ],
  "routing": { "domainStrategy": "IPIfNonMatch", "rules": [ /* … */ ] },
  "dns": { "servers": ["1.1.1.1"], "queryStrategy": "UseIP" }
}
```

`socks` / `http` inbounds (must be retained in all three modes):

```jsonc
{ "tag": "socks", "protocol": "socks", "listen": "127.0.0.1", "port": 10808,
  "settings": { "udp": true },
  "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true } }
{ "tag": "http",  "protocol": "http",  "listen": "127.0.0.1", "port": 10809,
  "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true } }
```

`api` inbound (only when `statsEnabled`):

```jsonc
{ "tag": "api-in", "protocol": "dokodemo-door", "listen": "127.0.0.1", "port": 10085,
  "settings": { "address": "127.0.0.1" } }
```

### 3.2 Complete TUN (Mode 2) Template

```jsonc
{
  "log": { "loglevel": "warning", "access": "none" },
  "inbounds": [
    { "tag": "socks", "protocol": "socks", "listen": "127.0.0.1", "port": 10808,
      "settings": { "udp": true },
      "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true } },
    { "tag": "http", "protocol": "http", "listen": "127.0.0.1", "port": 10809,
      "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true } },
    { "tag": "api-in", "protocol": "dokodemo-door", "listen": "127.0.0.1", "port": 10085,
      "settings": { "address": "127.0.0.1" } },
    {
      "tag": "tun-in",
      "protocol": "tun",
      "settings": {
        "name": "xraya-tun",
        "MTU": 1500,
        "gateway": ["198.18.0.1/15"],
        "dns": ["1.1.1.1"],
        "autoRoute": true,
        "autoSystemRoutingTable": ["0.0.0.0/0", "::/0"],
        "autoOutboundsInterface": "auto",
        "autoSystemDnsToGateway": true,
        "strictRoute": false,
        "stack": "gvisor"
      }
    }
  ],
  "outbounds": [
    { "tag": "proxy", "protocol": "vless",
      "settings": { "vnext": [ { "address": "node.example.com", "port": 443,
        "users": [ { "id": "39801d26-0556-455e-bd13-e0e03e96fb4e",
                     "encryption": "none", "flow": "xtls-rprx-vision" } ] } ] },
      "streamSettings": { "network": "tcp", "security": "reality",
        "realitySettings": { "serverName": "www.microsoft.com", "fingerprint": "chrome",
          "publicKey": "62WDNne41QIy9NtGzCsy9we4CXTeiHWvzwgZYSF59hk",
          "shortId": "ab12", "spiderX": "/" } } },
    { "tag": "direct", "protocol": "freedom", "settings": {} },
    { "tag": "block", "protocol": "blackhole", "settings": {} }
  ],
  "routing": { "domainStrategy": "IPIfNonMatch", "rules": [
    { "type": "field", "inboundTag": ["api-in"], "outboundTag": "api" },
    { "type": "field", "ip": ["geoip:private"], "outboundTag": "direct" } ] },
  "dns": { "servers": ["1.1.1.1"], "queryStrategy": "UseIP" }
}
```

**TUN responsibility boundaries (must be written into implementation comments)**

1. Routing and DNS are **all captured internally by xray**: `autoRoute=true` makes xray create the tun device and write
   system routes; `autoSystemRoutingTable=["0.0.0.0/0","::/0"]` captures the v4/v6 default routes;
   `autoSystemDnsToGateway=true` points system DNS at the tun gateway.
2. **`CaptureMode` writes no nft/iptables/ip route rules in TUN mode**:
   `installCommands(Tun, …)` must return an empty list; when the helper receives `mode=2`, it is **forbidden** to invoke
   `nft`/`iptables`/`ip route` (only read-only probing with `ip -br link show <device>` is allowed).
3. TUN mode **does not inject `sockopt.mark`**: loop prevention is handled by `autoOutboundsInterface:"auto"` (xray binds
   outbounds to the physical interface). Injecting a mark without configuring policy routing is an invalid configuration.
4. Elements of the `dns` array **must be IP literals**: `BuildOptions::dnsDirect` may be a DoH URL, so
   `ConfigBuilder` must convert "non-IP → fall back to `1.1.1.1`" (keep the existing `tunDnsServer()` logic).
5. When the user has not enabled explicit DNS settings, TUN mode resolves the proxy server hostname through
   `dnsDirect` (direct, to avoid a proxy resolution loop) and resolves all other domains with TCP DNS
   (`tcp://8.8.8.8`, `tcp://8.8.4.4`) routed through the proxy outbound. Plain local DNS is avoided because
   on-path DNS poisoning would otherwise return wrong addresses for sites such as Google AI Studio.

### 3.3 Complete TPROXY (Mode 3) Template

```jsonc
{
  "log": { "loglevel": "warning", "access": "none" },
  "inbounds": [
    { "tag": "socks", "protocol": "socks", "listen": "127.0.0.1", "port": 10808,
      "settings": { "udp": true },
      "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true } },
    { "tag": "http", "protocol": "http", "listen": "127.0.0.1", "port": 10809,
      "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true } },
    { "tag": "api-in", "protocol": "dokodemo-door", "listen": "127.0.0.1", "port": 10085,
      "settings": { "address": "127.0.0.1" } },
    {
      "tag": "tproxy-in",
      "protocol": "dokodemo-door",
      "listen": "0.0.0.0",
      "port": 10810,
      "settings": { "network": "tcp,udp", "followRedirect": true },
      "streamSettings": { "sockopt": { "tproxy": "tproxy", "mark": 7994 } },
      "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true }
    }
  ],
  "outbounds": [
    { "tag": "proxy", "protocol": "vless",
      "settings": { "vnext": [ { "address": "node.example.com", "port": 443,
        "users": [ { "id": "39801d26-0556-455e-bd13-e0e03e96fb4e",
                     "encryption": "none", "flow": "xtls-rprx-vision" } ] } ] },
      "streamSettings": { "network": "tcp", "security": "reality",
        "realitySettings": { "serverName": "www.microsoft.com", "fingerprint": "chrome",
          "publicKey": "62WDNne41QIy9NtGzCsy9we4CXTeiHWvzwgZYSF59hk",
          "shortId": "ab12", "spiderX": "/" },
        "sockopt": { "mark": 7994 } } },
    { "tag": "direct", "protocol": "freedom", "settings": {},
      "streamSettings": { "sockopt": { "mark": 7994 } } },
    { "tag": "block", "protocol": "blackhole", "settings": {} }
  ],
  "routing": { "domainStrategy": "IPIfNonMatch", "rules": [
    { "type": "field", "inboundTag": ["api-in"], "outboundTag": "api" },
    { "type": "field", "ip": ["geoip:private"], "outboundTag": "direct" } ] },
  "dns": { "servers": ["1.1.1.1"], "queryStrategy": "UseIP" }
}
```

Hard constraints:

- `settings` **must** be `{"network":"tcp,udp","followRedirect":true}`.
- tproxy mode may appear **only** in `streamSettings.sockopt.tproxy`, with value `"tproxy"`.
- **Strictly forbidden**: `settings.tproxy` (an erroneous pattern from an earlier WIP). `xray -test` **does not** report an error
  (tested: `settings.tproxy` is silently ignored), so it must be caught by JSON structural assertions (§7.4, t6).
- `listen` must be `0.0.0.0` (transparent sockets need a wildcard to accept any original destination).
- `port` must be `effectiveCapturePort` and must match `--on-port` in the rules exactly.

### 3.4 Complete REDIRECT (Mode 4) Template

```jsonc
{
  "log": { "loglevel": "warning", "access": "none" },
  "inbounds": [
    { "tag": "socks", "protocol": "socks", "listen": "127.0.0.1", "port": 10808,
      "settings": { "udp": true },
      "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true } },
    { "tag": "http", "protocol": "http", "listen": "127.0.0.1", "port": 10809,
      "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true } },
    { "tag": "api-in", "protocol": "dokodemo-door", "listen": "127.0.0.1", "port": 10085,
      "settings": { "address": "127.0.0.1" } },
    {
      "tag": "redirect-in",
      "protocol": "dokodemo-door",
      "listen": "0.0.0.0",
      "port": 10810,
      "settings": { "network": "tcp", "followRedirect": true },
      "streamSettings": { "sockopt": { "tproxy": "redirect", "mark": 7994 } },
      "sniffing": { "enabled": true, "destOverride": ["http","tls","quic"], "routeOnly": true }
    }
  ],
  "outbounds": [
    { "tag": "proxy", "protocol": "vless",
      "settings": { "vnext": [ { "address": "node.example.com", "port": 443,
        "users": [ { "id": "39801d26-0556-455e-bd13-e0e03e96fb4e",
                     "encryption": "none", "flow": "xtls-rprx-vision" } ] } ] },
      "streamSettings": { "network": "tcp", "security": "reality",
        "realitySettings": { "serverName": "www.microsoft.com", "fingerprint": "chrome",
          "publicKey": "62WDNne41QIy9NtGzCsy9we4CXTeiHWvzwgZYSF59hk",
          "shortId": "ab12", "spiderX": "/" },
        "sockopt": { "mark": 7994 } } },
    { "tag": "direct", "protocol": "freedom", "settings": {},
      "streamSettings": { "sockopt": { "mark": 7994 } } },
    { "tag": "block", "protocol": "blackhole", "settings": {} }
  ],
  "routing": { "domainStrategy": "IPIfNonMatch", "rules": [
    { "type": "field", "inboundTag": ["api-in"], "outboundTag": "api" },
    { "type": "field", "ip": ["geoip:private"], "outboundTag": "direct" } ] },
  "dns": { "servers": ["1.1.1.1"], "queryStrategy": "UseIP" }
}
```

- `settings` **must** be `{"network":"tcp","followRedirect":true}` (**without** udp).
- `sockopt.tproxy` must be `"redirect"`.
- No `--tproxy-mark` and no policy routing are needed (§5.3, §5.5).
- See §4.5 for IPv6 UDP handling (must be explicitly rejected; it must not be allowed to bypass the proxy).

### 3.5 Hard Field-Type Constraints (with observed error text)

| Field | Correct type | Example | Consequence of an incorrect type (verbatim Xray 26.11.9 output) |
| --- | --- | --- | --- |
| `tun.settings.gateway` | `[]string` | `["198.18.0.1/15"]` | `json: cannot unmarshal string into Go struct field TunConfig.gateway of type []string` |
| `tun.settings.autoSystemRoutingTable` | `[]string` | `["0.0.0.0/0","::/0"]` | `… field TunConfig.autoSystemRoutingTable of type []string` |
| `tun.settings.autoOutboundsInterface` | `string` | `"auto"` | `json: cannot unmarshal bool into Go struct field TunConfig.autoOutboundsInterface of type string` |
| `tun.settings.autoSystemDnsToGateway` | `bool` | `true` | `json: cannot unmarshal string into Go struct field TunConfig.autoSystemDnsToGateway of type bool` |
| `tun.settings.autoRoute` | `bool` | `true` | Must be a JSON boolean; writing the string `"true"` is currently tolerated, but is **undefined behavior and must not be relied on** |
| `tun.settings.MTU` | `number` | `1500` | — |
| `tun.settings.dns` | `[]string` (IP literals) | `["1.1.1.1"]` | Non-IP values are rejected by xray or fail to resolve |
| `sockopt.mark` | `int32` | `7994` | `json: cannot unmarshal string into Go struct field Config.inbounds.0.streamSettings.sockopt.mark of type int32` |
| `sockopt.tproxy` | `string` enum | `"tproxy"` / `"redirect"` | Invalid values are currently tolerated (treated as off); **must be caught by assertions** |
| `dokodemo-door.settings.followRedirect` | `bool` | `true` | — |
| `dokodemo-door.settings.network` | `string` | `"tcp,udp"` / `"tcp"` | — |

### 3.6 Forbidden Items (each asserted by t6 and reviewed by t7)

1. `settings.tproxy` appears in any inbound (**most severe**, silently fails).
2. TUN `gateway` / `autoSystemRoutingTable` written as strings.
3. Any nft/iptables/`ip route` command appears in TUN mode.
4. TPROXY/REDIRECT `sockopt.tproxy` does not match the mode (tproxy ↔ redirect swapped).
5. Transparent inbound `port` does not match rule `--on-port` / `--to-ports`.
6. Transparent modes lack socks/http inbounds.
7. `mark` is 0 or negative, or `mark == tproxyMark`.
8. `capturePort` conflicts with socks/http/api.
9. REDIRECT `network` includes `udp`.
10. Any `blackhole` usage change outside `block` (keep current behavior to avoid routing regressions).

### 3.7 `capturePort` Resolution and Validation (ConfigBuilder and helper must use the same algorithm)

```text
effectiveCapturePort(opt):
  If 1 <= opt.capturePort <= 65535 → use directly
  Otherwise (0 or invalid):
    p = opt.httpPort + 1
    Loop at most 64 times:
      p exceeds 65535 → p = 1024 (wrap around)
      p ∉ {socksPort, httpPort, apiPort} → return p
      p += 1
  Fallback returns 10810

Validation (failure → XE-CORE-CAPTURE-026 / IPC E-PARAM):
  In range 1..65535
  Not equal to socksPort / httpPort / apiPort
```

`ConnectionController` must write the **effective port** (not the 0 in the configuration) into `BuildOptions::capturePort`
before passing it to `CaptureMode::Options::capturePort`, and must add `capturePortChanged(int)`
alongside `localPortsChanged`, ensuring the UI displays the same port that appears in the rules.

### 3.8 Test Records (Xray 26.11.9)

```text
$ /usr/bin/xray version
Xray 26.11.9 (Xray, Penetrates Everything.) cc94037-dirty (go1.27.4-X:nodwarf5 linux/amd64)

$ /usr/bin/xray -test -c full_tun.json      → Configuration OK.
$ /usr/bin/xray -test -c full_tproxy.json   → Configuration OK.
$ /usr/bin/xray -test -c full_redirect.json → Configuration OK.

$ /usr/bin/xray -test -c bad_gateway.json   → Failed … cannot unmarshal string into
                                              Go struct field TunConfig.gateway of type []string
$ /usr/bin/xray -test -c bad_mark.json      → Failed … sockopt.mark of type int32
$ /usr/bin/xray -test -c settings_tproxy.json → Configuration OK.   ← silently ignored; must rely on assertions
```

---

## 4. Mandatory Loop-Prevention Alignment (mark Consistency)

### 4.1 Two Marks: Why They Must Be Separate

| Constant | Value | Purpose | Where it appears |
| --- | --- | --- | --- |
| `kDefaultMark` (bypass mark) | `0x1f3a` = 7994 | Identifies "this is xray's own outbound connection" | Every connection-establishing outbound's `streamSettings.sockopt.mark`; nft `meta mark 0x1f3a return`; iptables `-m mark --mark 0x1f3a -j RETURN`; `ip rule fwmark 0x1f3a lookup main pref 90` |
| `kDefaultTproxyMark` (routing mark) | `0x1f3b` = 7995 | Routes captured packets through the `local` table back to the local transparent socket | `nft tproxy … meta mark set 0x1f3b` / iptables `--tproxy-mark 0x1f3b/0xffffffff`; `ip rule fwmark 0x1f3b lookup 7994 pref 100`; `ip route add local … table 7994` |

**Why they cannot be merged into one value** (observed evidence, see Appendix A.3):

```
# When policy routing exists, a local socket with that fwmark is forced through the local table:
$ ip rule add fwmark 7994 lookup 7994
$ ip route add local default dev lo table 7994
$ python3 -c 'socket.SO_MARK=7994 → connect(203.0.113.1:9)'
  → errno 101 Network is unreachable      # hijacked into the local table; no egress
$ python3 -c 'socket.SO_MARK=7995 → connect(...)'   # does not match the fwmark rule
  → normal path through the main table
```

That is: if `sockopt.mark` and `--tproxy-mark` have the same value, xray's own outbound connections are captured by `ip rule` back into
the `local` table → back to its own transparent inbound → **infinite loop**. Therefore the contract specifies:

- `mark` is the **identity/bypass** mark, whose sole source is `CaptureMode::kDefaultMark`;
- `tproxyMark` is the **routing** mark, whose sole source is `CaptureMode::kDefaultTproxyMark`, and **must != mark**;
- `ConfigBuilder::BuildOptions::mark` accepts only `mark`; `tproxyMark` is used only by the helper for rule generation and is
  **not** written into any xray configuration.

The exact meaning of "unified mark" is: **there is only one constant source for mark across the project**; `sockopt.mark` and firewall
bypass rules must use the same `mark`, and writing separate literals in `ConfigBuilder`/`CaptureRules` is forbidden;
the helper must assert "every `sockopt.mark` appearing in the config == the requested `mark`", otherwise `E-PARAM`.

### 4.2 Outbounds That Must Receive the Mark (TPROXY / REDIRECT)

| Outbound | Injection point | Consequence if missing |
| --- | --- | --- |
| `proxy` (vmess/vless/trojan/ss/hysteria2/socks/http) | `streamSettings.sockopt.mark` | The proxy's own connection to its server is captured by its own rules → loop |
| `direct` (`freedom`) | `streamSettings.sockopt.mark` | Direct traffic (private networks / regional split routing) is captured → loop + routing failure |
| Outbound that actually connects in the `dns` section (xray internal dns outbound) | Takes effect indirectly through the `proxy`/`direct` mark | DNS queries are captured → resolution loop |
| `block` (`blackhole`) | **Do not inject** (no connection is established) | None |

Implementation approach (handle uniformly at the end of `ConfigBuilder::build()`; do not write it separately in each `buildXxx()`):

```cpp
// Pseudocode: inject mark uniformly in transparent mode
if (opt.captureMode == kCaptureModeTproxy || opt.captureMode == kCaptureModeRedirect) {
    for (QJsonValue &v : outbounds) {
        QJsonObject o = v.toObject();
        if (o.value("protocol").toString() == "blackhole") continue;   // does not establish a connection
        QJsonObject stream = o.value("streamSettings").toObject();
        QJsonObject sockopt = stream.value("sockopt").toObject();
        sockopt.insert("mark", opt.mark);                              // same constant
        stream.insert("sockopt", sockopt);
        o.insert("streamSettings", stream);
        v = o;
    }
}
```

Note: `hysteria2` uses the `hysteria` transport, so its `streamSettings` may not exist → `streamSettings.sockopt` must be **created**;
do not assume it already exists; `shadowsocks` has no `streamSettings` → create it as well.

### 4.3 Exclusion Sets (nft/iptables must match)

| Set | Contents | Reason |
| --- | --- | --- |
| `lo` / loopback | `0.0.0.0/8`, `127.0.0.0/8`, `::1/128` | Local communication and the systemd-resolved stub (`127.0.0.53`) must not be captured |
| Private v4 | `10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`, `100.64.0.0/10` | Direct LAN access |
| Link-local | `169.254.0.0/16`, `fe80::/10` | mDNS/LLMNR, etc. |
| Multicast/broadcast | `224.0.0.0/4`, `240.0.0.0/4` (already includes `255.255.255.255`), `ff00::/8` | SSDP, mDNS, DHCP |
| Private v6 | `fc00::/7`, `::1/128` | ULA |
| Own ports | `socksPort`, `httpPort`, `apiPort`, `capturePort` (TCP; UDP only needs socks+capture) | Prevent re-capturing the "proxy entry point" → loop |
| Proxy servers | `excludeCidrs` (automatically added when `Profile::server` is an IP literal) | Defense in depth; **mark is the primary defense** (IPs for domain-name servers cannot be known in advance) |
| Local egress | iptables `OUTPUT -o lo` returns directly; nft `meta mark == mark` returns directly | Prevent local→local loops |

The handling of `127.0.0.53` must be stated explicitly: systemd-resolved's stub listens on loopback and belongs to the `127.0.0.0/8`
exclusion set, so neither TPROXY nor REDIRECT captures it; if the user sets `dnsDirect` to public DNS (such as `223.5.5.5`),
that UDP/53 traffic is captured and proxied under TPROXY (expected behavior); for REDIRECT, see §4.5.

### 4.4 IPv6 Leak Prevention

| Mode | IPv6 policy |
| --- | --- |
| TUN | `autoSystemRoutingTable` must contain `"::/0"`; `gateway` uses `198.18.0.1/15` (v4 private block; v6 is assigned by xray itself) → v6 default route enters tun; no leak |
| TPROXY | The nft `inet` table also writes `ip6 nexthdr tcp/udp tproxy ip6 to :port`; the iptables fallback uses `ip6tables -t mangle` (same chain names). If the system disables IPv6, `ip6tables` failures must be **tolerated** (`ignoreFailure`) and logged as warnings; they must not fail the whole operation |
| REDIRECT | TCP only: `ip6tables -t nat REDIRECT` can capture v6 TCP; **v6 UDP must be explicitly rejected** (§4.5), otherwise QUIC / DNS-over-UDP bypass the proxy. Before rejecting, allow `::1/128`, `fc00::/7`, `fe80::/10`, and `ff00::/8`; otherwise DHCPv6 (`fe80::` link-local) and mDNS/SSDP (`ff02::`) are broken |

**IPv4 DNS is also part of the leak-prevention surface**: under REDIRECT, public UDP/53 and UDP/853 are rejected by default (§4.5),
preventing systemd-resolved upstream queries or application-provided resolvers from bypassing the proxy and connecting directly; `127.0.0.53` remains usable because it falls within
the `127.0.0.0/8` exclusion set. TPROXY/TUN do not need this rejection because UDP itself is proxied.

If `net.ipv6.conf.all.disable_ipv6=1`: capability probing returns `ipv6=false`, rule generation skips all v6 entries,
and the UI shows the localized UI label ("IPv6 is disabled on this system; no leak-prevention rules are needed").

### 4.5 UDP Handling When REDIRECT Is TCP-Only

REDIRECT's `dokodemo-door` listens only on TCP, so UDP must be **handled explicitly**; silent direct connections are not allowed.
**Secure by default (fail-closed)**: any UDP traffic with "no proxy path" is rejected rather than allowed to connect directly.

The order within the chains must match §4.3 exactly: **allow first (mark / loopback / private / own ports), then reject**.
The reverse order breaks `127.0.0.53` (systemd-resolved stub), DHCPv6, and LAN discovery (mDNS/SSDP).

```text
nft (the nat table cannot reject, so use filter chains in the same table):
  chain reject_udp {
      type filter hook prerouting priority filter; policy accept;
      ip daddr @reserved4 return
      ip6 daddr @reserved6 return
      udp dport @local_ports return
      meta nfproto ipv6 meta l4proto udp reject with icmpv6 type port-unreachable
      meta l4proto udp udp dport 53 reject with icmp type port-unreachable
      meta l4proto udp udp dport 443 reject with icmp type port-unreachable
      meta l4proto udp udp dport 853 reject with icmp type port-unreachable
  }
  chain reject_udp_out {
      type filter hook output priority filter; policy accept;
      meta mark 0x1f3a return
      ip daddr @reserved4 return
      ip6 daddr @reserved6 return
      udp dport @local_ports return
      meta nfproto ipv6 meta l4proto udp reject with icmpv6 type port-unreachable
      meta l4proto udp udp dport 53 reject with icmp type port-unreachable
      meta l4proto udp udp dport 443 reject with icmp type port-unreachable
      meta l4proto udp udp dport 853 reject with icmp type port-unreachable
  }
```

**Default disposition table (`redirectRejectAllUdp = false`, the default)**

| Traffic | Default disposition | Reason |
| --- | --- | --- |
| UDP to own ports / loopback / private / link-local / multicast | `return` (allow) | §4.3 exclusion set; protects `127.0.0.53`, DHCPv6, mDNS/SSDP |
| IPv6 UDP (any port outside the exclusion set) | `reject with icmpv6 type port-unreachable` | No IPv6 UDP proxy path; direct rejection is better than a silent leak |
| IPv4 UDP/53 (**public DNS**) | `reject with icmp type port-unreachable` | **Rejected by default**: otherwise plaintext DNS leaks directly (including systemd-resolved upstream queries to 8.8.8.8, etc.). After rejection, resolution must go through the xray `dns` section (§3.4); failure is fail-closed |
| IPv4 UDP/853 (DoT, non-standard but present) | `reject with icmp type port-unreachable` | Same as above; encrypted DNS traffic must not bypass either |
| IPv4 UDP/443 (QUIC) | `reject with icmp type port-unreachable` | Forces browsers to fall back to TCP; otherwise QUIC bypasses REDIRECT |
| Other IPv4 UDP ports (NTP, games, WebRTC, etc.) | Allow (direct) | These protocols have no "via proxy" path, and rejecting them would directly break usability; the leak surface is controllable |
| `Options::redirectRejectAllUdp = true` | **All** IPv4 UDP rejected (exclusion set still allowed) | One-switch tightening for strict environments; UI must warn that this breaks NTP/games/WebRTC |

DNS leak-prevention **closed-loop explanation** (must be written into implementation comments and UI prompts):

1. Public UDP/53 is rejected → a system resolver that connects directly to public DNS will fail. Therefore, in REDIRECT mode,
   `BuildOptions::dnsEnabled` **should be true**, with the xray `dns` section taking over resolution;
   during `enable`, if the helper finds no `dns` section in `config` and `redirectRejectQuic`/DNS rejection is in effect,
   it logs a warning and returns `error.detail` (non-blocking, but visible in logs and UI).
2. `127.0.0.53:53` (systemd-resolved stub) is allowed because it falls within `@reserved4`, so **the local stub remains usable**;
   if the stub's upstream is public DNS, that upstream query is rejected—this is expected behavior; the user should point
   `dnsDirect` at xray or use proxy DNS.
3. Under REDIRECT, **no** UDP forwarding is done (dokodemo-door listens only on TCP), so rejection is the only honest disposition;
   for full UDP proxying, switch to TPROXY or TUN (UI text must explain this trade-off).

Equivalent iptables fallback (also allow first, then reject):

```bash
iptables  -t filter -N XRAYA_REJECT   # ignore if it already exists
iptables  -t filter -F XRAYA_REJECT
iptables  -t filter -A XRAYA_REJECT -m mark --mark 0x1f3a -j RETURN
iptables  -t filter -A XRAYA_REJECT -d 127.0.0.0/8 -j RETURN
iptables  -t filter -A XRAYA_REJECT -d 10.0.0.0/8 -j RETURN
iptables  -t filter -A XRAYA_REJECT -d 172.16.0.0/12 -j RETURN
iptables  -t filter -A XRAYA_REJECT -d 192.168.0.0/16 -j RETURN
iptables  -t filter -A XRAYA_REJECT -d 169.254.0.0/16 -j RETURN
iptables  -t filter -A XRAYA_REJECT -d 224.0.0.0/4 -j RETURN
iptables  -t filter -A XRAYA_REJECT -p udp --dport 10808 -j RETURN
iptables  -t filter -A XRAYA_REJECT -p udp --dport 10810 -j RETURN
iptables  -t filter -A XRAYA_REJECT -p udp --dport 53  -j REJECT --reject-with icmp-port-unreachable
iptables  -t filter -A XRAYA_REJECT -p udp --dport 443 -j REJECT --reject-with icmp-port-unreachable
iptables  -t filter -A XRAYA_REJECT -p udp --dport 853 -j REJECT --reject-with icmp-port-unreachable
iptables  -t filter -A XRAYA_REJECT -p udp -j RETURN        # fallback when redirectRejectAllUdp=false
ip6tables -t filter -N XRAYA_REJECT6
ip6tables -t filter -F XRAYA_REJECT6
ip6tables -t filter -A XRAYA_REJECT6 -d ::1/128   -j RETURN
ip6tables -t filter -A XRAYA_REJECT6 -d fc00::/7  -j RETURN
ip6tables -t filter -A XRAYA_REJECT6 -d fe80::/10 -j RETURN
ip6tables -t filter -A XRAYA_REJECT6 -d ff00::/8  -j RETURN
ip6tables -t filter -A XRAYA_REJECT6 -p udp -j REJECT --reject-with icmp6-port-unreachable
iptables  -t filter -C OUTPUT -j XRAYA_REJECT  || iptables  -t filter -A OUTPUT -j XRAYA_REJECT
ip6tables -t filter -C OUTPUT -j XRAYA_REJECT6 || ip6tables -t filter -A OUTPUT -j XRAYA_REJECT6
```

When `redirectRejectAllUdp = true`, simply remove the `iptables ... -p udp -j RETURN` fallback rule
(the nft version is analogous: the implicit allow at the end of the two chains comes from the chain policy `accept`,
so append an explicit `meta l4proto udp reject with icmp type port-unreachable` after 853 in both chains).

### 4.6 Consistency Assertions (helper side + test side)

During `enable`, the helper must assert each item one by one; any failure → `E-PARAM`, **without writing to disk or modifying rules**:

1. Every `streamSettings.sockopt.mark` in the configuration equals the requested `mark`.
2. The transparent inbound's `sockopt.tproxy` matches `mode` (3→`tproxy`, 4→`redirect`).
3. The transparent inbound's `settings` exactly equals the contract value (one extra `tproxy` field fails).
4. The transparent inbound's `port` == the requested `capturePort`.
5. No `settings.tproxy` exists (recursively scan the entire JSON; any key named `tproxy` whose parent key is `settings` fails).
6. In TUN mode, no `streamSettings.sockopt.mark` exists (preserve mode 2's bypass semantics).

On the test side (t6), **structural assertions** must be performed on the `QJsonObject` produced by `ConfigBuilder::build()`; it is not enough to check the
`xray -test` exit code (`settings.tproxy` is silently ignored, as tested).

---

## 5. Rule Templates and Idempotent Sequences

### 5.1 nftables Structure (`inet xray_capture` Dedicated Table)

```text
table inet xray_capture
├── set reserved4      ipv4_addr, flags interval   (loopback/private/link-local/multicast/reserved)
├── set reserved6      ipv6_addr, flags interval
├── set local_ports    inet_service                (socks/http/api/capturePort)
├── set proxy_addrs    ipv4_addr, flags interval   (proxy server IPs, may be empty)
├── chain prerouting   type filter hook prerouting priority mangle   (TPROXY)
│  or  type nat    hook prerouting priority dstnat                   (REDIRECT)
├── chain output       type route  hook output     priority mangle   (TPROXY)
│  or  type nat    hook output priority dstnat                       (REDIRECT)
└── chain reject_udp / reject_udp_out  type filter hook … priority filter (UDP handling for REDIRECT only)
```

Why use a dedicated table: `destroy table inet xray_capture` clears it atomically with one command and never deletes user rules;
the table name is fixed, simplifying residue detection in §6 (`nft list table inet xray_capture` exit code is the probe).

### 5.2 Full TPROXY nft Ruleset (can be passed directly to `nft -f`)

```nft
destroy table inet xray_capture
table inet xray_capture {
    set reserved4 {
        type ipv4_addr
        flags interval
        elements = { 0.0.0.0/8, 10.0.0.0/8, 100.64.0.0/10, 127.0.0.0/8,
                     169.254.0.0/16, 172.16.0.0/12, 192.168.0.0/16,
                     224.0.0.0/4, 240.0.0.0/4 }
    }
    set reserved6 {
        type ipv6_addr
        flags interval
        elements = { ::1/128, fc00::/7, fe80::/10, ff00::/8 }
    }
    set local_ports {
        type inet_service
        elements = { 10808, 10809, 10810 }
    }
    set proxy_addrs {
        type ipv4_addr
        flags interval
    }

    chain prerouting {
        type filter hook prerouting priority mangle; policy accept;
        meta mark 0x1f3a return
        ip daddr @reserved4 return
        ip6 daddr @reserved6 return
        ip daddr @proxy_addrs return
        meta l4proto { tcp, udp } th dport @local_ports return
        ip protocol tcp meta mark set 0x1f3b tproxy ip to :10810 accept
        ip6 nexthdr tcp meta mark set 0x1f3b tproxy ip6 to :10810 accept
        ip protocol udp meta mark set 0x1f3b tproxy ip to :10810 accept
        ip6 nexthdr udp meta mark set 0x1f3b tproxy ip6 to :10810 accept
    }

    chain output {
        type route hook output priority mangle; policy accept;
        meta mark 0x1f3a return
        ip daddr @reserved4 return
        ip6 daddr @reserved6 return
        ip daddr @proxy_addrs return
        meta l4proto { tcp, udp } th dport @local_ports return
        meta l4proto { tcp, udp } meta mark set 0x1f3b
    }
}
```

Key points:

- `meta mark 0x1f3a return` goes **first**: xray's own outbound connections never enter the capture chain (§4.1).
- `prerouting` uses `priority mangle` (filter type); `output` uses `type route` (rerouting is required).
- The `tproxy` statement also sets `meta mark set 0x1f3b`, paired with `ip rule fwmark 0x1f3b`.
- `@local_ports` must include `capturePort`: prevents "already redirected/tproxied packets" from being captured a second time.
- The generator must replace `10808/10809/10810` with the **actual ports**, and deduplicate ports other than `capturePort`.

### 5.3 Full REDIRECT nft Ruleset

```nft
destroy table inet xray_capture
table inet xray_capture {
    set reserved4 {
        type ipv4_addr
        flags interval
        elements = { 0.0.0.0/8, 10.0.0.0/8, 100.64.0.0/10, 127.0.0.0/8,
                     169.254.0.0/16, 172.16.0.0/12, 192.168.0.0/16,
                     224.0.0.0/4, 240.0.0.0/4 }
    }
    set reserved6 {
        type ipv6_addr
        flags interval
        elements = { ::1/128, fc00::/7, fe80::/10, ff00::/8 }
    }
    set local_ports {
        type inet_service
        elements = { 10808, 10809, 10810 }
    }
    set proxy_addrs {
        type ipv4_addr
        flags interval
    }

    chain prerouting {
        type nat hook prerouting priority dstnat; policy accept;
        meta mark 0x1f3a return
        ip daddr @reserved4 return
        ip6 daddr @reserved6 return
        ip daddr @proxy_addrs return
        tcp dport @local_ports return
        meta l4proto tcp redirect to :10810
    }

    chain output {
        type nat hook output priority dstnat; policy accept;
        meta mark 0x1f3a return
        ip daddr @reserved4 return
        ip6 daddr @reserved6 return
        ip daddr @proxy_addrs return
        tcp dport @local_ports return
        meta l4proto tcp redirect to :10810
    }

    chain reject_udp {
        type filter hook prerouting priority filter; policy accept;
        ip daddr @reserved4 return
        ip6 daddr @reserved6 return
        udp dport @local_ports return
        meta nfproto ipv6 meta l4proto udp reject with icmpv6 type port-unreachable
        meta l4proto udp udp dport 53 reject with icmp type port-unreachable
        meta l4proto udp udp dport 443 reject with icmp type port-unreachable
        meta l4proto udp udp dport 853 reject with icmp type port-unreachable
    }

    chain reject_udp_out {
        type filter hook output priority filter; policy accept;
        meta mark 0x1f3a return
        ip daddr @reserved4 return
        ip6 daddr @reserved6 return
        udp dport @local_ports return
        meta nfproto ipv6 meta l4proto udp reject with icmpv6 type port-unreachable
        meta l4proto udp udp dport 53 reject with icmp type port-unreachable
        meta l4proto udp udp dport 443 reject with icmp type port-unreachable
        meta l4proto udp udp dport 853 reject with icmp type port-unreachable
    }
}
```

- The **allow portion of both `reject_udp*` chains must be in the exact same order as `prerouting`/`output`**: first `mark`,
  then `@reserved4`/`@reserved6`, then `@proxy_addrs` (if enabled), then `@local_ports`, and only then reject.
  This directly implements §4.5's default disposition table; wrong ordering breaks `127.0.0.53`, DHCPv6, and mDNS/SSDP.
- When `Options::redirectRejectAllUdp = true`, append
  `meta l4proto udp reject with icmp type port-unreachable` at the end of both chains (after 853; append at the same position in `reject_udp_out`).
- No `ip rule` / `ip route` is needed.
- `redirect to :10810` uses the **addressless** form (the kernel handles local 127.0.0.1), avoiding redirecting
  v6 connections to a v4 address in v6 scenarios.

### 5.4 iptables Fallback (when nft is unavailable)

Principle: **modify only the helper's own chains**; every command includes `-w 5` (wait for the xtables lock); all delete-type commands use `ignoreFailure`.

TPROXY (mangle):

```bash
# 0) Create chains (ignore if they already exist) + flush the helper's own chains (idempotent)
iptables -w 5 -t mangle -N XRAYA_TPROXY      || true
iptables -w 5 -t mangle -F XRAYA_TPROXY
iptables -w 5 -t mangle -N XRAYA_TPROXY_OUT  || true
iptables -w 5 -t mangle -F XRAYA_TPROXY_OUT
# 1) Remove old jumps (idempotent)
iptables -w 5 -t mangle -D PREROUTING -p tcp -j XRAYA_TPROXY      || true
iptables -w 5 -t mangle -D PREROUTING -p udp -j XRAYA_TPROXY      || true
iptables -w 5 -t mangle -D OUTPUT -p tcp -j XRAYA_TPROXY_OUT      || true
iptables -w 5 -t mangle -D OUTPUT -p udp -j XRAYA_TPROXY_OUT      || true
# 2) Exclusion sets (expand @reserved into individual -d rules)
iptables -w 5 -t mangle -A XRAYA_TPROXY -m mark --mark 0x1f3a -j RETURN
iptables -w 5 -t mangle -A XRAYA_TPROXY -d 127.0.0.0/8 -j RETURN
iptables -w 5 -t mangle -A XRAYA_TPROXY -d 10.0.0.0/8 -j RETURN
# … (remaining reserved4 entries; use ip6tables with the same chain names for reserved6)
iptables -w 5 -t mangle -A XRAYA_TPROXY -p tcp --dport 10810 -j RETURN
iptables -w 5 -t mangle -A XRAYA_TPROXY -p udp --dport 10810 -j RETURN
iptables -w 5 -t mangle -A XRAYA_TPROXY -p tcp --dport 10808 -j RETURN
iptables -w 5 -t mangle -A XRAYA_TPROXY -p udp --dport 10808 -j RETURN
# 3) Capture
iptables -w 5 -t mangle -A XRAYA_TPROXY -p tcp -j TPROXY --on-port 10810 --tproxy-mark 0x1f3b/0xffffffff
iptables -w 5 -t mangle -A XRAYA_TPROXY -p udp -j TPROXY --on-port 10810 --tproxy-mark 0x1f3b/0xffffffff
# 4) Local outbound
iptables -w 5 -t mangle -A XRAYA_TPROXY_OUT -m mark --mark 0x1f3a -j RETURN
iptables -w 5 -t mangle -A XRAYA_TPROXY_OUT -o lo -j RETURN
iptables -w 5 -t mangle -A XRAYA_TPROXY_OUT -p tcp -j MARK --set-mark 0x1f3b
iptables -w 5 -t mangle -A XRAYA_TPROXY_OUT -p udp -j MARK --set-mark 0x1f3b
# 5) Attach chains
iptables -w 5 -t mangle -A PREROUTING -p tcp -j XRAYA_TPROXY
iptables -w 5 -t mangle -A PREROUTING -p udp -j XRAYA_TPROXY
iptables -w 5 -t mangle -A OUTPUT -p tcp -j XRAYA_TPROXY_OUT
iptables -w 5 -t mangle -A OUTPUT -p udp -j XRAYA_TPROXY_OUT
# 6) Policy routing
ip rule del fwmark 0x1f3b lookup 7994 pref 100 || true
ip rule del fwmark 0x1f3a lookup main pref 90  || true
ip -6 rule del fwmark 0x1f3b lookup 7994 pref 100 || true
ip -6 rule del fwmark 0x1f3a lookup main pref 90  || true
ip route del local 0.0.0.0/0 dev lo table 7994 || true
ip -6 route del local ::/0   dev lo table 7994 || true
ip route replace local 0.0.0.0/0 dev lo table 7994
ip route replace local ::/0      dev lo table 7994 || true
ip rule add fwmark 0x1f3a lookup main pref 90
ip -6 rule add fwmark 0x1f3a lookup main pref 90 || true
ip rule add fwmark 0x1f3b lookup 7994 pref 100
ip -6 rule add fwmark 0x1f3b lookup 7994 pref 100 || true
```

REDIRECT (nat):

```bash
iptables -w 5 -t nat -N XRAYA_REDIRECT || true
iptables -w 5 -t nat -F XRAYA_REDIRECT
iptables -w 5 -t nat -D PREROUTING -p tcp -j XRAYA_REDIRECT || true
iptables -w 5 -t nat -D OUTPUT     -p tcp -j XRAYA_REDIRECT || true
iptables -w 5 -t nat -A XRAYA_REDIRECT -m mark --mark 0x1f3a -j RETURN
iptables -w 5 -t nat -A XRAYA_REDIRECT -d 127.0.0.0/8 -j RETURN
# … remaining reserved4 entries
iptables -w 5 -t nat -A XRAYA_REDIRECT -p tcp --dport 10810 -j RETURN
iptables -w 5 -t nat -A XRAYA_REDIRECT -p tcp -j REDIRECT --to-ports 10810
iptables -w 5 -t nat -A PREROUTING -p tcp -j XRAYA_REDIRECT
iptables -w 5 -t nat -A OUTPUT     -p tcp -j XRAYA_REDIRECT
# UDP handling: see §4.5 (filter table XRAYA_REJECT / XRAYA_REJECT6)
```

Uninstall (common to both modes, all `ignoreFailure`):

```bash
iptables -w 5 -t mangle -D PREROUTING -p tcp -j XRAYA_TPROXY
iptables -w 5 -t mangle -D PREROUTING -p udp -j XRAYA_TPROXY
iptables -w 5 -t mangle -D OUTPUT -p tcp -j XRAYA_TPROXY_OUT
iptables -w 5 -t mangle -D OUTPUT -p udp -j XRAYA_TPROXY_OUT
iptables -w 5 -t mangle -F XRAYA_TPROXY
iptables -w 5 -t mangle -X XRAYA_TPROXY
iptables -w 5 -t mangle -F XRAYA_TPROXY_OUT
iptables -w 5 -t mangle -X XRAYA_TPROXY_OUT
# REDIRECT-specific chains (both modes attempt cleanup; deleting nonexistent objects is tolerated)
iptables  -w 5 -t nat    -D PREROUTING -p tcp -j XRAYA_REDIRECT || true
iptables  -w 5 -t nat    -D OUTPUT     -p tcp -j XRAYA_REDIRECT || true
iptables  -w 5 -t nat    -F XRAYA_REDIRECT || true
iptables  -w 5 -t nat    -X XRAYA_REDIRECT || true
iptables  -w 5 -t filter -D OUTPUT -j XRAYA_REJECT  || true
ip6tables -w 5 -t filter -D OUTPUT -j XRAYA_REJECT6 || true
iptables  -w 5 -t filter -F XRAYA_REJECT  || true
iptables  -w 5 -t filter -X XRAYA_REJECT  || true
ip6tables -w 5 -t filter -F XRAYA_REJECT6 || true
ip6tables -w 5 -t filter -X XRAYA_REJECT6 || true
ip rule del fwmark 0x1f3b lookup 7994
ip rule del fwmark 0x1f3a lookup main
ip route del local 0.0.0.0/0 dev lo table 7994 || true
ip -6 route del local ::/0 dev lo table 7994 || true
```

**Forbidden**: using `iptables-restore` without `--noflush`: it flushes the entire table and destroys existing user rules.

### 5.5 Backend Selection

```text
probe():
  nft      = findExecutable("nft")
  iptables = findExecutable("iptables") && findExecutable("ip6tables")
  backend  = request is auto ? (nft ? Nftables : (iptables ? Iptables : None)) : requested value
  backend == None → E-TOOL
```

- Prefer nft: atomic, supports `destroy`, single-table isolation, no `-w` lock needed.
- iptables fallback: only when `nft` is absent (older distributions/minimal systems).
- The state file must record the actual `backend`, and uninstall must use the same backend (avoid "installed with nft, uninstalled with iptables").

### 5.6 install / uninstall / cleanup Sequence (Idempotent)

| Phase | Sequence | Idempotency guarantee |
| --- | --- | --- |
| Preflight | `nft -c -f <ruleset>` (TPROXY/REDIRECT); `ip -V`; port-conflict checks | Pure validation, no side effects; failure → `E-RULES` |
| install | `nft -f <ruleset>` (including `destroy table`, single transaction) → `ip rule/route` → start xray → write state | Repeated execution produces the same result; run `del` before `ip rule add` |
| uninstall | Stop xray process group → `ip rule del` / delete only the helper's own local routes → `nft destroy table` → delete state | Repeated execution succeeds; delete commands tolerate "not found"; never flush an entire table |
| cleanup (residue) | Read state file → run uninstall according to `mode`/`backend` → force-clean helper-owned nft/iptables/policy-routing objects → delete state | Works when "no state file but residue exists"; TUN itself installs no rules and its enable path skips stateless rule probes, but it uninstalls the previous mode's residue based on the old state file/in-memory state |
| switch | uninstall(old) → install(new) | See §1.4 |

The idempotent form of `ip rule add` must be "del first, then add", not add alone (a repeated add returns
`RTNETLINK answers: File exists`, which aborts a `set -e` script).

---

## 6. Crash Residue Cleanup

### 6.1 State File Fields (`/run/xraya/capture-state.json`, root 0600)

| Field | Type | Description |
| --- | --- | --- |
| `schemaVersion` | int | `1` |
| `active` | bool | Whether rules are installed (**the sole authoritative criterion**) |
| `dirty` | bool | Rollback/cleanup incomplete; next startup must force cleanup |
| `mode` | string | `tun` / `tproxy` / `redirect` |
| `modeValue` | int | 2/3/4 |
| `backend` | string | `none` / `nft` / `iptables` (**never write `auto`**; what is written to disk must be the resolved result) |
| `capturePort` | int | Effective port (must match in rules, config, and state) |
| `mark` | int | Bypass mark (used for validation and cleanup) |
| `tproxyMark` | int | Routing mark |
| `routeTable` | int | Policy routing table |
| `tunDevice` | string | TUN device name |
| `socksPort` / `httpPort` / `apiPort` | int | Ports (used for validation during cleanup) |
| `objects` | string[] | Installed objects: `nft:inet xray_capture`, `ipt:mangle:XRAYA_TPROXY`, `ipt:mangle:XRAYA_TPROXY_OUT`, `iprule:0x1f3b/7994`, `iproute:7994`; TUN installs no external rule objects and is fixed to `[]` |
| `configPath` | string | `/run/xraya/xray-config.json` |
| `corePid` | int | Helper-supervised xray pid |
| `helperPid` | int | Helper's own pid (used to determine whether the previous helper is dead) |
| `installedAt` | int | epoch seconds |
| `lastError` | string | Most recent `E-*` |

Writes must be atomic (`QSaveFile` / `O_TMPFILE`+`rename`), permissions `0600 root:root`.
`/run` is tmpfs: after reboot the state file and rules disappear together and are naturally consistent; **do not** put the state file in
`~/.config` (that would contradict the fact that rules disappeared with the reboot and cause erroneous cleanup).

Cleanup must preserve the real mode from state: `mode=tun` only stops leftover xray and deletes state; it **must not** be
rewritten as `tproxy` just to "clean thoroughly" and then run `ip rule` / `ip route` / firewall commands (§3.2 item 2).

### 6.2 helper Startup / Restart Cleanup

```text
helper main():
 1. Parse --socket/--state; create QLocalServer (failure → exit code 3, recorded by systemd)
 2. Read state file:
    a. Does not exist and `nft list table inet xray_capture` exists → force destroy + log (the last crash happened very early)
    b. Exists and active=true → treat as "abnormal exit last time":
       - If the process corresponding to state.helperPid is still alive (same pid and matching cmdline) → a second helper exists;
         exit directly (exit code 4) to avoid dual instances
       - Otherwise run §5.6 cleanup according to backend (stop corePid, remove rules, remove policy routing)
       - Cleanup succeeds → delete state file; fails → dirty=true and retain
    c. Exists and dirty=true → same forced cleanup as above
    d. Exists and active=false → delete state file (stale)
 3. Clean up stale xray-config.json under /run/xraya (0600 and mtime > 1h)
 4. Enter event loop and wait for clients
```

`Restart=on-failure` ensures that after the helper is killed it reruns the cleanup above.

### 6.3 Application Startup Detection and Idempotent Cleanup

`MainWindow` calls the following in its constructor (alongside the existing `SystemProxy::cleanupResidual`; see
`src/MainWindow.cpp` around line 570):

```cpp
connect(m_capture, &CaptureMode::cleanupFinished, this,
        [this](quint64, bool cleaned, int code, const QString &message) {
            if (cleaned)
                appendLog(QStringLiteral("Cleaned up capture rules left behind by the previous abnormal exit"));
            else if (code != 0)
                appendLog(QStringLiteral("Failed to clean up capture residue: %1").arg(message));
        });
m_capture->cleanupResidualAsync();
```

`cleanupResidualAsync()` behavior:

```text
1. If the helper socket node, the state file, and any `/proc/net/unix` listener for the socket path are all absent → immediately return cleanupFinished(id, false, 0, "")
   (the GUI process does not spawn nft, avoiding launching the root service on every startup; helper startup's prepare() inventories nft/iptables/policy-routing residue)
2. Otherwise connect to helper (socket activation starts it automatically), send {"op":"cleanup"}
3. On response → cleanupFinished(id, cleaned, code, message)
4. Timeout 15s → cleanupFinished(id, false, Timeout, "Capture helper did not respond")
```

Idempotency requirement: 3 consecutive calls to `cleanupResidualAsync()` must produce 3 success callbacks,
and from the second call onward `cleaned=false` (no residue left to clean).

### 6.4 Fault-Injection Acceptance (required for t6)

| Injection | Expected |
| --- | --- |
| `kill -9` the helper after installing TPROXY | Rules remain; app restart → `cleanupResidualAsync` cleans them; `nft list table inet xray_capture` returns non-zero |
| `kill -9` the GUI after installation | Helper heartbeat times out after 6s → stop xray, remove rules, delete state; `pgrep -f 'xray run'` is empty |
| Delete the state file after installation | On helper restart, use the `nft list table` probe as fallback cleanup per §6.2(a) |
| State file `active=true` but nft table does not exist | Cleanup is treated as successful; delete the state file without error |
| `dirty=true` | Unconditionally rerun cleanup |

---

## 7. Code Contract

### 7.1 `src/support/CaptureMode.h` (t2 lands as-is; t4 implements without changing signatures)

```cpp
#pragma once
//
// Traffic capture mode (CaptureMode) public contract.
//
// Design constraints (must update docs/capture-modes.md and obtain captain approval before changing signatures):
//   1. Rule generation is pure: produces only argv / nft text and never executes it, for unit tests and helper reuse.
//   2. Execution happens only in the root helper xraya-captured (Unix socket JSON IPC); the GUI never escalates privileges.
//   3. Capability probing must return immediately: only stat/findExecutable, no spawning processes or waiting on socket timeouts.
//   4. All lifecycle operations are asynchronous: enableAsync/disableAsync/cleanupResidualAsync only send requests,
//      with results returned via signals; never block the GUI thread.
//   5. Failures must roll back: no enable failure path may leave residual rules (see §1.3).

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QtGlobal>

class CaptureMode : public QObject
{
    Q_OBJECT

public:
    // Same values as BuildOptions::captureMode and settings.json:captureMode.
    enum Mode {
        LocalOnly   = 0,  // Off: local socks/http inbounds only
        SystemProxy = 1,  // System proxy: generated xray config is identical to LocalOnly
        Tun         = 2,  // TUN virtual adapter: routing and DNS are handled by xray autoRoute
        Tproxy      = 3,  // TPROXY: TCP+UDP transparent proxy; requires policy routing
        Redirect    = 4,  // REDIRECT: TCP-only transparent proxy; no policy routing needed
    };
    Q_ENUM(Mode)

    // State machine (§1.2).
    enum class State { Disconnected, Preparing, Active, Stopping, Failed };
    Q_ENUM(State)

    // Stable error codes: never throw exceptions or return magic strings.
    enum class ErrorCode {
        None = 0,
        UnsupportedPlatform,   // Non-Linux
        HelperMissing,         // xraya-captured not installed or socket does not exist
        HelperUnavailable,     // Socket exists but cannot connect / handshake failed
        PeerRejected,          // Peer rejected or socket access denied (wheel/permissions)
        ProtocolError,         // Invalid protocol version or frame
        Busy,                  // Existing client or in-flight request
        InvalidMode,           // Mode out of range
        InvalidPort,           // capturePort not in 1..65535
        PortConflict,          // capturePort conflicts with socks/http/api
        InvalidOptions,        // Invalid mark/tproxyMark/routeTable/CIDR/tunDevice
        ToolMissing,           // Neither nft nor iptables is available
        RulesRejected,         // Rule pre-validation (nft -c / iptables-restore --test) failed
        ApplyFailed,           // Rule/policy routing application failed
        CoreFailed,            // xray configuration validation failed or startup/readiness timeout
        Timeout,               // IPC timeout or lost heartbeat
        RollbackFailed,        // Rollback failed; residue remains (state file marked dirty)
        StateFailed,           // State file read/write failed
        Denied,                // Install-time Polkit denial
        Internal,              // Other
    };
    Q_ENUM(ErrorCode)

    // Rule backend (§5.5). Auto appears only in requests; state/probe results are only one of
    // None / Nftables / Iptables (Auto is never written to disk, avoiding ambiguity).
    enum class Backend { Auto = 0, None = 1, Nftables = 2, Iptables = 3 };
    Q_ENUM(Backend)

    enum class KernelSupport { Unknown = 0, Available = 1, Missing = 2 };
    Q_ENUM(KernelSupport)
    enum class ListenerState { Unknown = 0, Listening = 1, NotListening = 2 };
    Q_ENUM(ListenerState)

    // One rule command. ignoreFailure is used for idempotent steps such as "delete a nonexistent object".
    struct Command {
        QStringList argv;
        bool ignoreFailure = false;
    };

    // Capability probe result (immediate, cacheable, directly callable on the UI thread).
    struct Capabilities {
        bool linuxPlatform = false;
        bool helperInstalled = false;   // Binary exists
        bool helperSocket = false;      // /run/xraya/capture.sock is a socket node
        bool helperSocketAccessDenied = false;
        ListenerState helperListener = ListenerState::Unknown;
        bool tunDevice = false;         // /dev/net/tun exists
        bool nft = false;
        bool iptables = false;
        bool ipv6 = false;              // IPv6 not disabled
        bool inWheelGroup = false;
        Backend backend = Backend::None;   // Actually available backend; None if both are missing
        KernelSupport nftTproxy = KernelSupport::Unknown;
        KernelSupport iptablesTproxy = KernelSupport::Unknown;
    };

    struct HelperStatus {
        bool known = false;
        int protocolVersion = 0;
        QString helperVersion;
        bool dirty = false;
        State state = State::Disconnected;
        Mode mode = Mode::LocalOnly;
        int capturePort = 0;
        Backend backend = Backend::None;
        QString diagnostic;
    };

    // Inputs. All fields are filled by the caller; the helper validates them again.
    struct Options {
        int capturePort = 0;              // 0 = automatic (scan starting at httpPort + 1)
        int socksPort = 10808;
        int httpPort = 10809;
        int apiPort = 10085;
        // Absolute path to the xray executable (required for TUN/TPROXY/REDIRECT, supervised by helper).
        // Empty string = not provided → validateOptions returns InvalidOptions.
        // Caller (ConnectionController) must pass the canonical path of Settings::corePath();
        // the helper also performs full trust validation per §2.5.1 (whitelisted directory/root:root/not writable/TOCTOU protection).
        QString xrayPath;
        int mark = kDefaultMark;          // Bypass mark, written to sockopt.mark
        int tproxyMark = kDefaultTproxyMark;  // Routing mark, must != mark
        int routeTable = kDefaultRouteTable;
        QString tunDevice = QStringLiteral("xraya-tun");
        int tunMtu = kTunMtu;
        QString tunGateway = QStringLiteral("198.18.0.1/15");
        QStringList tunAutoSystemRoutingTable = {QStringLiteral("0.0.0.0/0"),
                                                 QStringLiteral("::/0")};
        QString tunOutboundsInterface = QStringLiteral("auto");
        bool tunSystemDnsToGateway = true;
        QStringList excludeCidrs;         // Additional exclusions (proxy server IPs, etc.)
        bool redirectRejectQuic = true;   // REDIRECT: reject UDP/443
        bool redirectRejectAllUdp = false; // REDIRECT: reject all IPv4 UDP
        Backend backend = Backend::Auto;  // Auto = probe in nft → iptables order
    };

    static constexpr int kDefaultCapturePort = 0;
    static constexpr int kDefaultMark = 0x1f3a;        // 7994
    static constexpr int kDefaultTproxyMark = 0x1f3b;  // 7995
    static constexpr int kDefaultRouteTable = 7994;
    static constexpr int kTunMtu = 1500;
    static constexpr int kMaxPortValue = 65535;
    static constexpr int kRequestTimeoutMs = 15000;
    static constexpr int kEnableTimeoutMs = 30000;
    static constexpr int kHeartbeatIntervalMs = 2000;
    static constexpr int kPeerTimeoutMs = 6000;
    static constexpr int kProtocolVersion = 1;
    static constexpr int kMaxFrameBytes = 64 * 1024;

    static inline constexpr char kDefaultTunDevice[] = "xraya-tun";
    static inline constexpr char kSocketPath[] = "/run/xraya/capture.sock";
    static inline constexpr char kStatePath[] = "/run/xraya/capture-state.json";
    static inline constexpr char kRuntimeConfigPath[] = "/run/xraya/xray-config.json";
    static inline constexpr char kNftTable[] = "xray_capture";
    static inline constexpr char kIptTproxyChain[] = "XRAYA_TPROXY";
    static inline constexpr char kIptTproxyOutChain[] = "XRAYA_TPROXY_OUT";
    static inline constexpr char kIptRedirectChain[] = "XRAYA_REDIRECT";
    static inline constexpr char kIptRejectChain[] = "XRAYA_REJECT";
    static inline constexpr char kIptReject6Chain[] = "XRAYA_REJECT6";

    static CaptureMode *instance();

    explicit CaptureMode(QObject *parent = nullptr);
    ~CaptureMode() override;

    // ---- Read-only state ----
    Mode mode() const;
    State state() const;
    int effectiveCapturePort() const;
    Backend backend() const;
    ErrorCode lastErrorCode() const;
    QString lastErrorMessage() const;
    quint64 lastRequestId() const;
    HelperStatus helperStatus() const;
    bool helperDirty() const;
    QString helperVersion() const;

    // ---- Capability probing (immediate, no spawning, non-blocking) ----
    static Capabilities probe();
    static bool isSupported(Mode mode);
    static bool isSupported(int mode);
    static QString unsupportedReason(Mode mode);   // Chinese text, passed directly to UI
    static bool isLinuxPlatform();
    static bool hasTunDevice();
    static bool hasNft();
    static bool hasIptables();
    static bool isPrivileged();                    // euid == 0 (for logging only)
    static bool tunDeviceNameValid(const QString &name);

    // ---- Pure functions: validation and derivation ----
    static ErrorCode validateOptions(Mode mode, const Options &options,
                                     QString *error = nullptr);
    static int effectiveCapturePort(const Options &options);
    static QString modeKey(Mode mode);             // "local"/"system-proxy"/"tun"/"tproxy"/"redirect"
    static Mode modeFromKey(const QString &key);
    static Mode modeFromInt(int value);
    static QString errorCodeKey(ErrorCode code);   // "helper-missing" …
    static QString stateKey(State state);
    static QString backendKey(Backend backend);

    // ---- Pure functions: rule generators (implemented in CaptureRules.cpp; declared here only) ----
    static QString nftRulesetText(Mode mode, const Options &options);
    static QList<Command> nftInstallCommands(Mode mode, const Options &options);
    static QList<Command> nftUninstallCommands(Mode mode, const Options &options);
    static QList<Command> iptablesInstallCommands(Mode mode, const Options &options);
    static QList<Command> iptablesUninstallCommands(Mode mode, const Options &options);
    static QList<Command> policyRoutingInstallCommands(const Options &options);
    static QList<Command> policyRoutingUninstallCommands(const Options &options);
    static QList<Command> installCommands(Mode mode, const Options &options, Backend backend);
    static QList<Command> uninstallCommands(Mode mode, const Options &options, Backend backend);
    static QStringList installedObjects(Mode mode, Backend backend);

    // ---- Pure functions: IPC payloads (for unit testing, no network I/O) ----
    static QJsonObject buildEnableRequest(quint64 id, Mode mode, const Options &options,
                                          const QJsonObject &xrayConfig);
    static QJsonObject buildSimpleRequest(quint64 id, const QString &op);
    static bool parseResponse(const QByteArray &line, QJsonObject *response,
                              QString *error);

    // ---- Asynchronous lifecycle (sends requests only; results arrive via signals) ----
    void enableAsync(Mode mode, const Options &options, const QJsonObject &xrayConfig);
    void disableAsync();
    void cleanupResidualAsync();
    void shutdown();   // Called on exit: send disable + bye, wait at most 3s

    // ---- Test injection ----
    static void setSocketPathForTesting(const QString &path);
    static void setCapabilitiesForTesting(const Capabilities &caps);
    static void clearTestingOverrides();

signals:
    void stateChanged(CaptureMode::State state);
    void modeChanged(int mode);
    void enableFinished(quint64 requestId, int mode, int errorCode, const QString &message);
    void disableFinished(quint64 requestId, int errorCode, const QString &message);
    void cleanupFinished(quint64 requestId, bool cleaned, int errorCode,
                         const QString &message);
    void coreReady(int capturePort);
    void coreExited(int exitCode);
    void helperUnavailable(const QString &reason);
    void helperStatusChanged();
    void logLine(const QString &line);

private:
    class Private;
    Private *d = nullptr;
};
```

Implementation constraints:

- `enableAsync` must set `state` to `Preparing` and emit `stateChanged` **before returning from the same event-loop turn**,
  ensuring the UI immediately disables tray items.
- All signal parameters use `int` instead of enums (avoiding queued connections needing `qRegisterMetaType`).
- `probe()` results may be cached for 2 s, but individual probes such as `hasTunDevice()`/`hasNft()` must stat every time.
- `probe()` may read procfs/sysfs (no process spawning) to distinguish a missing socket node from a live
  `/proc/net/unix` listener and to detect missing `nft_tproxy` / `xt_TPROXY` kernel support; unavailable modes
  must explain the actionable reboot/module-load step in the localized reason.
- The `instance()` singleton must match the existing `SystemProxy::instance()` style (if no such function exists, hold it as a member;
  **must not** define a static object in the header).

### 7.2 New `BuildOptions` Fields (`src/xray/ConfigBuilder.h`)

```cpp
struct BuildOptions {
    // …existing fields remain unchanged…

    // 0..4, same values as CaptureMode::Mode.
    int captureMode = 0;
    // Transparent proxy port; 0 = automatic (scan starting at httpPort + 1, avoiding socks/http/api).
    int capturePort = 0;
    // Bypass mark: under TPROXY/REDIRECT, written to streamSettings.sockopt.mark of every connection-establishing outbound.
    // Must equal CaptureMode's mark; ignored under TUN/LocalOnly/SystemProxy.
    // Default value comes directly from CaptureMode::kDefaultMark — this is the only constant definition allowed across the project;
    // do not write the literal 0x1f3a here again (§4.1 single-source rule).
    int mark = CaptureMode::kDefaultMark;
    // TUN parameters (used only when captureMode == 2).
    QString tunDevice = QStringLiteral("xraya-tun");
    int tunMtu = 1500;
    QString tunGateway = QStringLiteral("198.18.0.1/15");
    QStringList tunAutoSystemRoutingTable = {QStringLiteral("0.0.0.0/0"),
                                             QStringLiteral("::/0")};
    QString tunOutboundsInterface = QStringLiteral("auto");
    bool tunSystemDnsToGateway = true;
};
```

`ConfigBuilder` namespace constants:

```cpp
inline constexpr int kCaptureModeLocalOnly = 0;
inline constexpr int kCaptureModeSystemProxy = 1;
inline constexpr int kCaptureModeTun = 2;
inline constexpr int kCaptureModeTproxy = 3;
inline constexpr int kCaptureModeRedirect = 4;
inline constexpr char kCodeCapture026[] = "XE-CORE-CAPTURE-026";
inline constexpr char kTagTunIn[] = "tun-in";
inline constexpr char kTagTproxyIn[] = "tproxy-in";
inline constexpr char kTagRedirectIn[] = "redirect-in";
```

**Dependency direction**: `src/xray/ConfigBuilder.h` must `#include "support/CaptureMode.h"` and reference the mark **only** through
`CaptureMode::kDefaultMark`. Do not define another `kDefaultCaptureMark` or write the `0x1f3a` literal in `ConfigBuilder`—otherwise §4.1's "single source" is broken and t6 fails due to drift between the two.
`CaptureMode.h` does not depend on `ConfigBuilder.h` in reverse; there is no cycle.

**Convention**: `ConfigBuilder` only reads `mark` and **does not know** `tproxyMark` (that is the helper's concern);
`ConfigBuilder` generates no firewall text (separation of responsibilities, avoiding rule drift in two places).

### 7.3 Error Code Convention

| Code | Layer | Trigger |
| --- | --- | --- |
| `XE-CORE-CAPTURE-026` | ConfigBuilder (build time) | captureMode out of range; capturePort out of range/automatic selection failure/conflict with a local port; invalid mark; invalid TUN gateway/routing-table field |
| `XE-CAPTURE-PEER-060` | CaptureMode (runtime) | SO_PEERCRED validation failed (not wheel / not active / dead) |
| `XE-CAPTURE-HELPER-061` | CaptureMode | helper not installed / socket unavailable / handshake failed |
| `XE-CAPTURE-TIMEOUT-062` | CaptureMode | IPC timeout, lost heartbeat |
| `XE-CAPTURE-APPLY-063` | helper → GUI | Rule or policy routing application failed |
| `XE-CAPTURE-ROLLBACK-064` | helper → GUI | Rollback failed, residue remains |
| `XE-CAPTURE-BUSY-065` | CaptureMode | Existing client / in-flight request |
| `XE-CAPTURE-CORE-066` | helper → GUI | xray configuration validation failed or startup/readiness timeout |
| `XE-CAPTURE-DENIED-067` | install time | Polkit denied |

Mapping rule: `CaptureMode::ErrorCode` → the string codes above (`errorCodeKey()` and the table must be bidirectionally consistent);
`ConnectionController::fail(code, message)` passes them through directly, and `MainWindow` is responsible only for display.

### 7.4 Implementation Discipline (t3/t4 must comply)

1. Recursively forbid `settings.tproxy`: `ConfigBuilder` self-checks once after building; a hit returns `kCodeCapture026`.
2. Mark injection must be done uniformly **after** `build()` collects `outbounds`; scattering it across `buildXxx()` is forbidden.
3. All `CaptureRules` generators must be **pure functions**: no I/O, no `QProcess`, no randomness, reentrant.
4. The helper executes only constant argv; any string from IPC may be used only as **file content** or, after whitelist validation, as a single argv element (`tunDevice` regex, CIDR regex); shell string concatenation is forbidden.
5. Do not run `QProcess::start("pkexec" ...)` in the GUI process (an earlier WIP approach that must be removed).
6. No blocking waits: all GUI-side helper interaction uses `QLocalSocket` + the event loop.

---

## 8. UI Contract

### 8.1 Settings Page (`src/SettingsPage.*`)

| Control | objectName | Type | Constraint |
| --- | --- | --- | --- |
| Capture mode dropdown | `systemProxyModeDropdown` (**keep the existing name**; GUI tests assert it) | `M3::Dropdown` | Exactly 5 items, order and text verbatim with §1.1 |
| Transparent proxy port | `capturePortField` | `M3::NumberField` | Range `0..65535`; `0` displays the localized UI label ("Auto"); editable only in modes 3/4 |
| Conflict hint | `captureModeHint` | `QLabel` | On conflict, `text` contains the localized UI label ("conflict") and `property("level")=="danger"` |
| Apply capture immediately switch | `systemProxyNowSwitch` (keep existing) | `M3::Switch` | Valid only in mode 1; modes 3/4 are driven by the connection flow |
| System proxy bypass | `systemProxyBypassEdit` (keep existing) | `QLineEdit` | Unchanged |
| REDIRECT strict UDP rejection | `redirectRejectAllUdpSwitch` | `M3::Switch` | Visible/editable only in mode 4; default **off** (`false`) |

Interaction rules:

1. In modes 0/1/2, `capturePortField` is disabled and displays the localized UI label ("Auto"); it is enabled in modes 3/4.
2. On a port conflict (same as socks/http/api) → `captureModeHint` displays the localized UI label ("Transparent port %1 conflicts with a local port"),
   and **does not write** to Settings (refuses save), keeping the previous valid value.
3. Unavailable modes (missing helper / missing `/dev/net/tun` / non-Linux / non-wheel):
   `M3::Dropdown` **has no** per-item disable API (`Item` has only `text`/`data`), so:
   - append a clear localized reason via the localized UI label, e.g. "TUN virtual adapter (unavailable: missing /dev/net/tun)";
   - when the user selects an unavailable item, immediately revert to the current valid item (`QSignalBlocker` prevents recursion; see existing precedent in
     `src/SettingsPage.cpp` around lines 505-516), and show the full reason in `captureModeHint`.
4. Switching modes only writes Settings and does not immediately escalate privileges; actual rule installation happens on the next connection (consistent with the existing
   port semantics that "changes take effect on the next connection").
5. `reload()` must populate the dropdown and port from `Settings::captureMode()`.
6. When mode 4 (REDIRECT) is selected, `captureModeHint` must always show the trade-off explanation (not only in error state):
   the localized UI label ("REDIRECT captures only TCP; public UDP/53, UDP/853, and UDP/443 are rejected to prevent leaks; for full UDP proxying, use TPROXY or TUN instead."). The text must contain the localized UI keyword meaning "reject" and the literal token `TPROXY`.
7. When `redirectRejectAllUdpSwitch` is turned on, `captureModeHint` appends the localized UI label ("This will reject all IPv4 UDP and may affect NTP, games, and WebRTC"), and sets `property("level")` to `warning`.
8. In mode 4, if `Settings::dnsEnabled() == false`, it must show
   the localized UI label ("Under REDIRECT, enabling DNS capture is recommended; otherwise public DNS queries will be rejected and resolution will fail").

### 8.2 Tray (`src/MainWindow::setupTray` / `rebuildTrayMenus`)

The "Proxy capture mode" submenu (`m_trayCaptureMenu`) has exactly 5 `QAction`s, with `data()` values `0..4`:

| Index | Text | When unavailable |
| --- | --- | --- |
| 0 | "Off (local ports only)" (localized UI label) | Always available |
| 1 | "System proxy (HTTP/SOCKS pointing to localhost)" (localized UI label) | Always available |
| 2 | "TUN virtual adapter (global capture)" (localized UI label) | `setEnabled(false)` + `setToolTip`/text suffix with localized reason |
| 3 | "TPROXY transparent proxy (TCP+UDP)" (localized UI label) | Same as above |
| 4 | "REDIRECT transparent proxy (TCP only)" (localized UI label) | Same as above |

Rules:

1. The tray uses `QMenu`/`QAction` and **supports a true disabled state**: unavailable items use `setEnabled(false)` and append
   the localized UI label pattern ("(unavailable: <reason>)") to `text()`; both must be present (disabled + reason visible).
2. While connecting/disconnecting (`Preparing`/`Stopping`/`Connecting`/`Disconnecting`) → all 5 items disabled.
3. Checkmark state is determined by `Settings::captureMode()`; after transparent mode takes effect, mode 1's checkmark must be cleared
   (mutual exclusion, §1.7).
4. Selecting an unavailable item produces no settings write (`QAction` is already disabled, so it is naturally blocked).
5. When mode 3/4 is active, the tray status text uses the localized UI label form ("Captured (TPROXY · 10810)"), so the user can confirm the port.

### 8.3 Persistence and Migration

`settings.json` adds:

```json
{ "captureMode": 3, "capturePort": 10810 }
```

Migration (`Settings::fromJson`):

```text
If captureMode exists and is 0..4 → adopt it
Otherwise, if systemProxyAuto exists → captureMode = systemProxyAuto ? 1 : 0
Otherwise captureMode = 0
capturePort: default 0 (automatic); out of range → 0
```

Write-back (`Settings::toJson`): write both `captureMode` and `systemProxyAuto = (captureMode == 1)`, ensuring older versions read consistent semantics.

`mark`/`tproxyMark`/`routeTable` are **not** persisted as user settings (they are constants); if a
`captureMark` override appears in `settings.json`, it must be validated as `1..0x7fffffff` and `≠ tproxyMark`; if invalid, ignore it and log a warning.

APIs that `src/core/Settings.*` must add (implemented by t5, signatures locked):

```cpp
    // 0..4; out-of-range values are clamped to 0..4 in the setter; the getter always returns a valid value.
    int captureMode() const;
    void setCaptureMode(int mode);
    // 0 = automatic (scan starting at httpPort + 1); 1..65535 = fixed port.
    // When conflicting with socks/http/api, the setter refuses the write and keeps the previous value.
    int capturePort() const;
    void setCapturePort(int port);
    // Convenience predicate equivalent to captureMode() == 1 (for legacy code migration).
    bool systemProxyAuto() const;         // Keep; semantics converge to captureMode()==1
    void setSystemProxyAuto(bool enabled); // Equivalent to setCaptureMode(enabled ? 1 : 0)
```

Constraints:

1. `setSystemProxyAuto(true)` must **not modify** `capturePort`; it changes only `captureMode`.
2. `setCaptureMode(2|3|4)` does not automatically disable system proxy—mutual exclusion is guaranteed by `MainWindow`'s switch flow (§1.7);
   Settings only persists and produces no side effects.
3. `toJson()` must write both `captureMode` and `systemProxyAuto`; `fromJson()` prefers
   `captureMode`, and migrates from `systemProxyAuto` when it is missing (see above).
4. `resetToDefaults()` must set `captureMode=0` and `capturePort=0`.

### 8.4 Acceptance Criteria (t5 must provide evidence for each item on delivery)

| ID | Criterion | Verification method |
| --- | --- | --- |
| AC-UI-1 | Settings dropdown has exactly 5 items; text matches §1.1 verbatim | `findChild<M3::Dropdown*>("systemProxyModeDropdown")->count()==5`, compare each `itemText` |
| AC-UI-2 | `capturePortField` exists, range `0..65535`, 0 displays the localized UI label ("Auto") | `findChild<M3::NumberField*>("capturePortField")`; `minimum()==0 && maximum()==65535` |
| AC-UI-3 | On port conflict, show hint + refuse save | Set `capturePort=10808` (== socks) → `captureModeHint->text()` contains the localized UI label ("conflict"); `Settings::capturePort()` unchanged |
| AC-UI-4 | Tray menu has exactly 5 `QAction`s, `data` is 0..4, same order | `m_trayCaptureMenu->actions().size()==5`; compare each `data().toInt()` |
| AC-UI-5 | Unavailable modes in tray have `isEnabled()==false` and text contains a localized reason | Inject `Capabilities{tunDevice=false}` → item 2's `text()` contains the localized UI label ("unavailable") |
| AC-UI-6 | During `Preparing`/`Stopping`, all 5 items disabled | emit `stateChanged(Preparing)` → all `!isEnabled()` |
| AC-UI-7 | Mode 1 and 3/4 are mutually exclusive: after selecting 3, `systemProxyAuto()==false` and system proxy is restored | Enable system proxy first → select 3 → `SystemProxy::active()==false` |
| AC-UI-8 | No automatic system proxy while connecting (prevent stacking) | `captureMode=3` + `systemProxyAuto=true` → after connection success, `SystemProxy::active()==false` |
| AC-UI-9 | Migration: old `settings.json` with only `systemProxyAuto=true` → `captureMode()==1` | Write old JSON to a temporary directory, then assert after `Settings::load()` |
| AC-UI-10 | Capture failure does not falsely report `Connected` | Inject `enableFinished(code=CoreFailed)` → `ConnectionController::state()==Failed`; log contains `XE-CAPTURE-CORE-066` |
| AC-UI-11 | Mode 4 hint contains UDP trade-off explanation | Select mode 4 → `captureModeHint->text()` contains the localized UI keyword meaning "reject" and `TPROXY` |
| AC-UI-12 | `redirectRejectAllUdpSwitch` is visible only in mode 4, default false | Mode 3 → `isVisible()==false`; mode 4 → `isVisible()==true && isChecked()==false` |
| AC-UI-13 | When `xrayPath` is unset, no IPC is sent; failure occurs locally | Clear `corePath` → `enableAsync` pre-validation fails, `lastErrorCode()==CoreFailed`, and no socket connection is established |

---

## Appendix A: Observed Evidence for This Contract (2026-12-06, this host)

### A.1 Tools and Kernel

```text
$ /usr/bin/xray version
Xray 26.11.9 (Xray, Penetrates Everything.) cc94037-dirty (go1.27.4-X:nodwarf5 linux/amd64)
$ nft --version          → nftables v1.1.7 (Commodore Bullmoose #8)
$ iptables --version     → iptables v1.8.13 (nf_tables)
$ ip -V                  → ip utility, iproute2-7.3.0
$ systemctl --version    → systemd 262 (262.2-1-arch)
$ id                     → uid=1000(rbrx) gid=1000(rbrx) groups=…,998(wheel)
$ unshare -rn true       → exit 0 (isolated testing possible)
```

### A.2 Xray Configuration Tests

| Configuration | Command | Result |
| --- | --- | --- |
| TUN (§3.2 complete) | `xray -test -c full_tun.json` | `Configuration OK.` |
| TPROXY (§3.3 complete) | `xray -test -c full_tproxy.json` | `Configuration OK.` |
| REDIRECT (§3.4 complete) | `xray -test -c full_redirect.json` | `Configuration OK.` |
| `gateway` written as a string | `xray -test` | `cannot unmarshal string into Go struct field TunConfig.gateway of type []string` |
| `autoSystemRoutingTable` written as a string | `xray -test` | `… of type []string` |
| `autoOutboundsInterface` written as a bool | `xray -test` | `cannot unmarshal bool into … of type string` |
| `autoSystemDnsToGateway` written as a string | `xray -test` | `cannot unmarshal string into … of type bool` |
| `sockopt.mark` written as a string | `xray -test` | `cannot unmarshal string into … sockopt.mark of type int32` |
| `settings.tproxy` (forbidden form) | `xray -test` | **`Configuration OK.`** (silently ignored → must rely on structural assertions) |
| `sockopt.tproxy: "bogus"` | `xray -test` | `Configuration OK.` (silently treated as off → must rely on structural assertions) |

### A.3 nft / iptables / Policy Routing Tests (`unshare -rn` Isolated Network Namespace)

```text
$ unshare -rn sh -c 'ip link set lo up; nft -c -f tproxy_final.nft'   → TPROXY_NFT_OK
$ unshare -rn sh -c 'ip link set lo up; nft -c -f redirect_final.nft'→ REDIRECT_NFT_OK
$ nft -f tproxy_final.nft (run twice)                                → idempotent, no errors
$ nft -f tproxy_final.nft → then nft -f redirect_final.nft          → table is replaced as a whole, no residue
$ nft delete table inet xray_capture                                 → deletion succeeded; deleting again reports No such file (must be tolerated)
$ nft "add rule inet t1 p ip protocol tcp meta mark set 0x1f3a tproxy ip to :10810 accept"
                                                                     → RULE_OK (the kernel accepts this statement order)
$ iptables-restore --test < ipt.rules                                → IPT_RESTORE_TEST_OK
$ iptables -t mangle -C PREROUTING -p tcp -j XRAYA_TPROXY || -A … (run twice)
                                                                     → only one jump exists (idempotent)
$ ip rule add fwmark 0x1f3b lookup 7994; ip route add local 0.0.0.0/0 dev lo table 7994
  (when lo is down) → Error: Nexthop device is not up
  (after ip link set lo up) → success; `ip -4 rule show` shows `32765: from all fwmark 0x1f3b lookup 7994`
```

### A.4 mark Semantics Tests (basis for §4.1)

```text
# Baseline: dummy0 default route; unmarked socket can connect normally
$ python3 markprobe.py 0      → errno None (normal send)
# Add policy routing: fwmark 7994 → table 7994 (local default dev lo)
$ ip rule add fwmark 7994 lookup 7994; ip route add local default dev lo table 7994
$ python3 markprobe.py 7994   → errno 101 Network is unreachable (hijacked into local table)
$ python3 markprobe.py 7995   → errno None (does not match fwmark rule; normal)
```

Conclusion: **the bypass mark and routing mark must have different values**; otherwise xray's own outbound traffic is captured by its own policy routing back into
the transparent inbound, forming a loop.

---

## Appendix B: Terminology

| Term | Meaning |
| --- | --- |
| Bypass mark | Identity mark placed on xray outbound sockets; the firewall uses it to `return` (do not capture) |
| Routing mark | Mark applied by TPROXY via `--tproxy-mark`; `ip rule fwmark` uses it to route packets into the `local` table |
| Atomic rollback | Either "rules + process are both present" or "both are absent"; intermediate states must not persist (nft single transaction / iptables three-phase + dirty) |
| Effective port | Result of `effectiveCapturePort()`; rules, configuration, and UI must all agree |
| Residue | State file `active=true` or an nft table / iptables own chain / `ip rule` still exists |
