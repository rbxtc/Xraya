#pragma once
//
// JSON-Lines IPC contract between helper and GUI (docs/capture-modes.md §2.6).
//
// Shared by the GUI (CaptureMode) and the root helper:
//   - GUI calls only build*/parse* to create and parse frames;
//   - helper additionally calls validate* for authoritative validation (GUI
//     validation is only a fast fail).
//
// Rules:
//   - Frame parsing trusts no field: lengths, types and ranges are all checked,
//     and failures return stable E-* codes.
//   - Unknown fields are ignored (forward compatible); known fields with the
//     wrong type are always E-PARAM.
//   - No I/O and no process spawning here.

#include "CaptureMode.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace CaptureIpc {

// §2.6 error code strings (IPC layer). The GUI maps them back to ErrorCode.
inline constexpr char kErrPeer[] = "E-PEER";
inline constexpr char kErrPeerGroup[] = "E-PEER-GROUP";
inline constexpr char kErrPeerDead[] = "E-PEER-DEAD";
inline constexpr char kErrProto[] = "E-PROTO";
inline constexpr char kErrParam[] = "E-PARAM";
inline constexpr char kErrBusy[] = "E-BUSY";
inline constexpr char kErrTool[] = "E-TOOL";
inline constexpr char kErrRules[] = "E-RULES";
inline constexpr char kErrApply[] = "E-APPLY";
inline constexpr char kErrCore[] = "E-CORE";
inline constexpr char kErrTimeout[] = "E-TIMEOUT";
inline constexpr char kErrRollback[] = "E-ROLLBACK";
inline constexpr char kErrState[] = "E-STATE";
inline constexpr char kErrDenied[] = "E-DENIED";
inline constexpr char kErrInternal[] = "E-INTERNAL";

// Operation names (§2.6).
inline constexpr char kOpHello[] = "hello";
inline constexpr char kOpEnable[] = "enable";
inline constexpr char kOpDisable[] = "disable";
inline constexpr char kOpCleanup[] = "cleanup";
inline constexpr char kOpStatus[] = "status";
inline constexpr char kOpPing[] = "ping";
inline constexpr char kOpBye[] = "bye";

// Maximum size of a `log` event message in UTF-8 bytes.
inline constexpr int kMaxLogMessageBytes = 4096;

// E-* -> ErrorCode. Unknown codes map to Internal.
CaptureMode::ErrorCode errorCodeFromKey(const QString &key);
// ErrorCode -> one of the E-* keys above (reverse mapping for helper and tests).
QString errorKeyFromCode(CaptureMode::ErrorCode code);

// ---- Construction ----

// enable request (§2.6 client -> helper field table, all fields present).
QJsonObject buildEnableRequest(quint64 id, CaptureMode::Mode mode,
                               const CaptureMode::Options &options,
                               const QJsonObject &xrayConfig);

// Requests without parameters (hello/disable/cleanup/status/ping/bye).
QJsonObject buildSimpleRequest(quint64 id, const QString &op);

// Success / error responses. message is a human-readable reason and detail is
// a short raw tool stderr excerpt.
QJsonObject buildSuccessResponse(quint64 id, const QJsonObject &extra = {});
QJsonObject buildErrorResponse(quint64 id, const QString &code, const QString &message,
                               const QString &detail = QString());

// Unsolicited helper event (id is fixed to 0).
QJsonObject buildEvent(const QString &event, const QJsonObject &payload = {});

// Truncate a log message to at most maxBytes UTF-8 bytes without splitting a
// multi-byte code point. Appends a marker when truncation occurs.
QString truncateLogMessage(const QString &message, int maxBytes = kMaxLogMessageBytes);

// Validate a `log` event payload (event == "log", message is a string within
// kMaxLogMessageBytes). Returns an empty string on success; on failure fills
// *error with an E-* key and, when available, *message with the text.
QString validateLogEvent(const QJsonObject &event, QString *message, QString *error);

// ---- Parsing ----

// Parse one response/event line. On success *response is the object; on
// failure *error is the reason. No schema validation is done here (helper and
// GUI share this lenient parser; semantic validation lives in validate*).
bool parseResponse(const QByteArray &line, QJsonObject *response, QString *error);

// Serialize a frame as a single line (appends '\n').
QByteArray encodeFrame(const QJsonObject &object);

// Single-line size limit (§2.6: <= 64 KiB).
bool frameWithinLimit(const QByteArray &line);

// ---- Validation (authoritative in helper, preflight in GUI) ----

// Validate every enable request field and write the result to *options.
// On failure returns E-* (callers use it as error.code) and fills *message.
QString validateEnableRequest(const QJsonObject &request, CaptureMode::Mode *mode,
                              CaptureMode::Options *options, QJsonObject *xrayConfig,
                              QString *message);

// Validate the common fields (v/id/op) of hello/disable/cleanup/status/ping/bye.
QString validateSimpleRequest(const QJsonObject &request, QString *op, quint64 *id,
                              QString *message);

// Validate consistency between the xray config and mode/ports/marks (§4.6).
// Structural assertions only: never executes xray or writes files.
QString validateXrayConfig(CaptureMode::Mode mode, const CaptureMode::Options &options,
                           const QJsonObject &config, QString *message);

// Pure string-level validation of xrayPath (§2.5.1 rule 1 + whitelist rule 4).
// Filesystem checks (lstat/fstat/permissions/TOCTOU) must happen in the helper.
QString validateXrayPathString(const QString &path, QString *message);

// Recursively look for a "tproxy" key whose parent key is "settings"
// (§3.6 most severe prohibition).
bool containsSettingsTproxy(const QJsonObject &config);

// Recursively collect every streamSettings.sockopt.mark value.
QList<int> collectSockoptMarks(const QJsonObject &config);

} // namespace CaptureIpc
