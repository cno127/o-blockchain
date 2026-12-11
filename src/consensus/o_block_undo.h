// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_O_BLOCK_UNDO_H
#define BITCOIN_CONSENSUS_O_BLOCK_UNDO_H

#include <uint256.h>

#include <string>

class CBlock;
class CBlockIndex;

/**
 * Issue #15: the identity and measurement databases are written only when a
 * block joins the active chain, and what the block wrote is undone when the
 * block leaves it.
 *
 * While a block's O transactions are processed, each record about to be
 * written is first noted in a journal kept per block: which record, and the
 * value it had before (or that it did not exist). The journal is stored in the
 * identity database before the record is written. Removing the block replays
 * the journal backwards and deletes it.
 */
namespace OConsensus {

/** Process the O transactions of a block that has just been connected to the
 *  active chain, keeping the journal of what they write. */
bool ApplyOBlockState(const CBlock& block, const CBlockIndex* pindex);

/** Put back the records the block wrote, from its journal. A block without a
 *  journal (no O record written, or connected before journals existed) is left
 *  alone. Returns false if a record could not be put back. */
bool UndoOBlockState(const uint256& block_hash);

/** Open / close the journal of a block. Between the two, the OJournal*
 *  functions record; outside, they do nothing. Opening a block that already
 *  has a journal (the block is connected a second time after an unclean stop)
 *  keeps the values noted the first time. */
void OJournalBegin(const uint256& block_hash);
void OJournalEnd();

/** Note the current value of a record, to be called before writing it. */
void OJournalUser(const std::string& user_key);
void OJournalWaterPrice(const uint256& measurement_id);
void OJournalExchangeRate(const uint256& measurement_id);
void OJournalInvite(const uint256& invite_id);

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_O_BLOCK_UNDO_H
