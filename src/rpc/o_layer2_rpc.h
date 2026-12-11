// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_RPC_O_LAYER2_RPC_H
#define BITCOIN_RPC_O_LAYER2_RPC_H

#include <string>

class uint256;

/** Name of the test option. Off by default, refused on mainnet (init.cpp). */
inline constexpr const char* O_LAYER2_PROTOTYPE_ARG = "-olayer2prototype";

/** Step 3: "maker" (default: the one batch maker) or "follower" (re-runs the maker's batches, makes none). */
inline constexpr const char* O_LAYER2_ROLE_ARG = "-olayer2role";
/** A follower's note of who the batch maker is: free text shown in its answers, never used to connect or to trust. */
inline constexpr const char* O_LAYER2_MAKER_ARG = "-olayer2maker";

/**
 * Make the node's one Layer 2 prototype instance and replay its log (`<datadir>/o_layer2_prototype.log`).
 * The instance id is SHA256("OL2I", genesis block hash): one instance per chain, for tests.
 * False = the log is there and does not replay; `error` says why.
 */
bool StartOLayer2Prototype(const uint256& genesis_hash, const std::string& log_path, bool follower, const std::string& maker_note, std::string& error);
void StopOLayer2Prototype();

#endif // BITCOIN_RPC_O_LAYER2_RPC_H
