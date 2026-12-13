// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_MEASUREMENT_O_INVITATION_DRAW_H
#define BITCOIN_MEASUREMENT_O_INVITATION_DRAW_H

#include <measurement/measurement_system.h>
#include <pubkey.h>
#include <uint256.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace OConsensus {
class CIdentityUserDB;
}

/**
 * Who is asked to measure: the pool of eligible users and the draw.
 *
 * Decided (13 December 2026, issue #16): nobody invites. The people asked to
 * measure a water price or an exchange rate are drawn at random from the pool
 * of eligible users. The article "How to Secure Accurate Measurements Without
 * Oracles" says who is in the pool: verified, live users, bound to the
 * currency of their place of birth.
 *
 * A draw is part of what every node must agree on: a block that carries
 * invitations is accepted only if every node draws the same people. So the
 * pool is read from the identity database as the chain wrote it, judged at the
 * time of the block, and the draw is seeded from block data. Nothing here
 * reads a clock, a counter kept in memory or a random source of the node.
 *
 * NOT CALLED BY THE NODE YET. These functions create no invitation and no
 * coin. They are the first step; creating the invitations in a block is the
 * next one.
 */
namespace OMeasurement {

/** The users who can be asked to measure for an O currency at a block:
 *    - verified, and the verification still runs at the time of the block;
 *    - active;
 *    - born in the currency (the birth currency of the verification);
 *    - with a valid public key linked to the identity.
 *  Sorted by the bytes of the key, each key once: the same list on every node
 *  that holds the same chain, whatever the order the database gives. */
std::vector<CPubKey> EligibleMeasurers(const OConsensus::CIdentityUserDB& db, const std::string& o_currency, int64_t block_time);

/** The pools of every currency at a block, from one reading of the users:
 *  for each O currency, what EligibleMeasurers gives for it. A currency nobody
 *  eligible was born in is not in the map. */
std::map<std::string, std::vector<CPubKey>> EligibleMeasurersByCurrency(const OConsensus::CIdentityUserDB& db, int64_t block_time);

/** The seed of one draw: the block before, the currency, the kind of
 *  measurement and the height. A draw for water prices and a draw for exchange
 *  rates at the same block are two draws. */
uint256 InvitationDrawSeed(const uint256& previous_block_hash, const std::string& o_currency, MeasurementType type, int height);

/** Draw `count` users from the pool, nobody twice. Fewer than `count` in the
 *  pool: the whole pool, in drawn order. The result depends on the SET of keys
 *  in the pool and on the seed, not on the order the pool is given in. */
std::vector<CPubKey> DrawMeasurers(const std::vector<CPubKey>& pool, int count, const uint256& seed);

} // namespace OMeasurement

#endif // BITCOIN_MEASUREMENT_O_INVITATION_DRAW_H
