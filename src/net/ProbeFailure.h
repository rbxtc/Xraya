#pragma once

// Machine-readable classification shared by both latency probes. Only a
// connection or request deadline makes a node eligible for timeout removal.
enum class ProbeFailure { None, Timeout, Refused, Resolution, Network, Configuration, Core };
