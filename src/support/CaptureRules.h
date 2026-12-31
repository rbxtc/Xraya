#pragma once
//
// Pure-function generator for firewall and policy-routing rules (docs/capture-modes.md §5).
//
// Discipline (§7.4):
//   - Functions here only produce strings or argv; never execute, do I/O, read the environment, or keep state;
//   - GUI and root helper share this generator so their rules cannot drift;
//   - Table/chain/set names and the ruleset path are compile-time constants and cannot be extended over IPC.
//
// CaptureMode's static generators (CaptureMode::nftRulesetText etc.) are implemented in
// CaptureRules.cpp and delegate to this namespace so no second copy of the rules exists.

#include "CaptureMode.h"

#include <QList>
#include <QString>
#include <QStringList>

namespace CaptureRules {

// Where the helper writes the ruleset (/run/xraya, root 0600). nft -c / nft -f both read it.
// Fixed constant: the GUI cannot choose an arbitrary ruleset path (§2.9).
inline constexpr char kRulesetPath[] = "/run/xraya/ruleset.nft";

// §4.3 exclusion set (compile-time constant; excludeCidrs may only append).
QStringList reserved4Cidrs();
QStringList reserved6Cidrs();

// Local proxy port set (socks/http/api/capturePort), deduplicated and sorted ascending.
QStringList localPorts(const CaptureMode::Options &options);

// Additional excluded networks (Options::excludeCidrs), split by address family and validated.
QStringList proxyCidrs4(const CaptureMode::Options &options);
QStringList proxyCidrs6(const CaptureMode::Options &options);

// CIDR syntax check: only [0-9a-fA-F:./], with a genuinely valid address and prefix length.
bool cidrValid(const QString &cidr);

// Convenience constructor for a single command.
CaptureMode::Command command(const QStringList &argv, bool ignoreFailure = false);

// nft full text (§5.2 TPROXY / §5.3 REDIRECT). Tun / LocalOnly / SystemProxy return empty.
QString nftRuleset(CaptureMode::Mode mode, const CaptureMode::Options &options);

// nft command sequence: [0] = `nft -c -f <ruleset>` (precheck), [1] = `nft -f <ruleset>`.
QList<CaptureMode::Command> nftInstall(CaptureMode::Mode mode,
                                       const CaptureMode::Options &options);
// Atomic table deletion; a second deletion fails, hence ignoreFailure.
QList<CaptureMode::Command> nftUninstall(CaptureMode::Mode mode,
                                         const CaptureMode::Options &options);

// iptables/ip6tables dedicated-chain fallback (§5.4). Touches only our chains; deletion commands tolerate missing objects.
QList<CaptureMode::Command> iptablesInstall(CaptureMode::Mode mode,
                                            const CaptureMode::Options &options);
QList<CaptureMode::Command> iptablesUninstall(CaptureMode::Mode mode,
                                              const CaptureMode::Options &options);

// Policy routing (§5.4 step 6): delete before add to stay idempotent.
QList<CaptureMode::Command> policyRoutingInstall(const CaptureMode::Options &options);
QList<CaptureMode::Command> policyRoutingUninstall(const CaptureMode::Options &options);

// Combined sequence (for the helper to execute directly).
QList<CaptureMode::Command> install(CaptureMode::Mode mode,
                                    const CaptureMode::Options &options,
                                    CaptureMode::Backend backend);
QList<CaptureMode::Command> uninstall(CaptureMode::Mode mode,
                                      const CaptureMode::Options &options,
                                      CaptureMode::Backend backend);

// Object list persisted in the state file (§6.1).
QStringList installedObjects(CaptureMode::Mode mode, CaptureMode::Backend backend);

// Hexadecimal mark text (nft/ip use "0x1f3a"; iptables uses "0x1f3a").
QString markHex(int mark);
// iptables mark mask syntax: "0x1f3a/0xffffffff".
QString markMask(int mark);

} // namespace CaptureRules
