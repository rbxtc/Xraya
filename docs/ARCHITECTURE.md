# Architecture

Xraya is a native Qt Widgets application that converts user-managed node
profiles into Xray configurations and supervises proxy connections.

## Modules

| Directory | Responsibility |
| --- | --- |
| src/core/ | Profile and settings models, share links, routing rules and the connection state machine. |
| src/parser/ | Share-URI, Clash, sing-box and YAML parsing. |
| src/net/ | Subscription fetching, GeoIP lookup, HTTP delay probing and route tracing. |
| src/store/ | ProfileStore owns the in-memory profiles, subscriptions and durable snapshots. |
| src/support/ | Paths, logging, atomic JSON storage, redaction, capture IPC and desktop integration. |
| src/xray/ | Configuration generation, local process supervision and statistics. |
| src/ui/ | Material 3 Expressive widgets painted from Theme palette values. |
| helper/ | Authenticated privileged IPC, Xray supervision and capture rule lifecycle. |
| src/ | MainWindow, map, bottom sheet, pages and TCP latency probing. |
| resources/ | Stylesheet template, icons, fonts and map data compiled into the application. |

The application and both test executables share the xraya_core static library.
The GUI tests use the same resources as the application.

## Connection flow

1. MainWindow resolves the requested local profile ID. During switching, the
   latest explicit request owns the next connection. Stop cancels queued work.
2. ConnectionController snapshots the profile, routing mode and health probe
   settings, validates configuration and waits for previous capture cleanup.
3. ConfigBuilder allocates separate local ports, excluding the API and capture
   listeners. Protocol settings use the public Xray JSON schema.
4. JsonStore creates an atomic backup of the previous valid configuration and
   commits the replacement with owner-only permissions.
5. XrayProcess runs configuration validation and starts the local core. Capture
   modes use the privileged helper to supervise the core instead.
6. Local listeners and process liveness must be ready. Transparent capture
   rules are installed only after the core listeners are ready. The helper
   rechecks the original client and core before reporting Active.
7. Rule, global proxy and custom routing modes use an authenticated loopback
   health inbound. Its first routing rule selects the proxy outbound even if
   a user rule would send the probe target directly or block it. Global direct
   mode probes the direct path through the regular SOCKS listener. A successful
   direct probe says nothing about the selected node's availability.
   ConnectionController reports Connected after the applicable probe succeeds,
   the required capture or desktop proxy state has been applied, and the core
   or capture state has been checked again.
8. Statistics and exit information are requested asynchronously. The last
   connected profile ID changes after a successful connection.

A successful health probe proves reachability to the configured probe target
at that time. It cannot establish the availability of every internet service.
Health and real-delay probes both accept complete HTTP error responses as
reachability evidence. They reject transfer errors, truncated responses and
bodies exceeding 2 MiB, even when a valid status line has arrived.

Shutdown stops capture and restores rules before releasing related runtime
state. Repeated shutdown calls are idempotent. If desktop proxy restoration
keeps the window open, a later connection restores the controller callbacks.
Unconfirmed capture rollback remains visible as dirty state and can be retried.

## Node and subscription ownership

ProfileStore separates stable local IDs from connection identities. Editing an
ID updates that exact record. Subscription refreshes preserve local IDs when
connection identities match. Removing a subscription can atomically move its
nodes into the manual group. Empty or invalid refresh results preserve existing
nodes and produce a failure.

Subscription replies are checked against request generation, subscription ID,
URL and object lifetime. Stale replies cannot overwrite newer edits. Remote
metadata is merged without replacing local refresh settings. Response size and
redirect handling are bounded.

## Latency probing

TCP and real-proxy batches share per-profile request ownership. Each queued
probe holds a connection identity snapshot. Edited or deleted targets reject
late results. The newest request owns a node badge when both probe types run.

Results update existing tree items without model resets. Latency sorting is
coalesced after pending results finish and preserves item identity, selection,
collapsed groups and scroll position. Failures have explicit timeout, refusal,
resolution, network, configuration and core categories. Failure details are
bounded and redacted before display. Only timeout results are eligible for
bulk timeout removal, and the active connection is excluded.

Cancellation aborts DNS lookups and sockets. Temporary Xray children are killed
and reaped asynchronously. Their reserved ports remain leased until process
exit. The last completion commits the batch before the probe is retired.
Synchronous failures schedule at most one refill per event turn. Batch
persistence failures restore the durable store and refresh badges.

## Persistence

- Profiles and subscription records live together in profiles.json. Legacy
  subscription files are accepted for migration.
- Settings live in settings.json in the configuration directory.
- JsonStore uses QSaveFile with owner-only permissions. Valid existing JSON is
  copied atomically to a backup before the main file is replaced.
- Directories and symbolic links are rejected as JSON files and backup sources.
  Corrupt regular files are quarantined for diagnosis.
- A failed profile save restores the last successful snapshot and emits the
  save error. A failed subscription schedule change also restores its editor.

## UI and motion

MainWindow retains the Map, Nodes, Routing, Logs and Settings page host,
persistent sidebar, map bottom sheet and right-side details. Existing localized
labels remain in place. Node bulk actions appear when a selection exists.
Less frequent and destructive operations are grouped in the More popup.

Theme palette values drive custom painting and stylesheet substitutions.
Native child labels use the same palette tokens. Page titles use a 24-pixel
bold font and subtitles use a 13-pixel font.

The Motion policy supports reduced motion and an explicit test override.
Hidden maps, loading buttons and indeterminate progress bars stop infinite
animations. Reduced-motion mode keeps static indicators visible. Finite button
shape transitions use 240 milliseconds and continue from their current state
when reversed.

## Concurrency and verification

UI state is owned by the GUI thread. Process I/O, sockets, DNS and timers use
Qt asynchronous APIs and guarded callbacks. The helper serializes privileged
transactions and authenticates peer credentials before returning mutable state.

The test executables cover strict JSON structure, real Xray client/server
loopback traffic, cancellation and destruction stress, persistence failures,
helper IPC, namespace capture smoke tests, layout and pixel assertions.
See [the test guide](../tests/README.md) for isolation and sanitizer commands.
