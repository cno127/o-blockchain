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
 *
 * The journal is stored once per block where it can be: the records a block's
 * messages name are noted ahead of every write and stored together, and so
 * are the currency statuses about to change. Each record is still written on
 * its own.
 */
namespace OConsensus {

/** Process the O transactions of a block that has just been connected to the
 *  active chain, keeping the journal of what they write. Then (issue #5)
 *  recompute the stability state of every currency from the measurements
 *  stored at this block, over the 7 days that end at THIS BLOCK'S TIME (not at
 *  the node's clock), under the same journal: removing the block puts the
 *  earlier state back. */
bool ApplyOBlockState(const CBlock& block, const CBlockIndex* pindex);
/*  The answer is about STORAGE only. A transaction the O rules do not accept
 *  is skipped and the answer stays true. False means the databases could not
 *  be written: what the block had already written was put back from its
 *  journal, and the caller must not connect the block (ConnectTip stops the
 *  node). Called before the block's coins reach the chain state. */

/** Has this node already applied this block (it has a journal)? A journal is
 *  written for every block that joins the chain, even when the block writes no
 *  record, and removed when the block leaves it. A block is applied only after
 *  it passed every check, so a block that has a journal was fully checked by
 *  this node. The state it was checked against is gone by then (the block's
 *  own records are in it), so what depends on that state, the mint of issue
 *  #16, cannot be computed a second time and is not: this is the case of a
 *  block read again at startup, or connected again after an unclean stop. */
bool OBlockStateApplied(const uint256& block_hash);

/** Put back the records the block wrote, from its journal. A block without a
 *  journal (connected before journals existed) is left alone. Returns false if a record could not be put back. */
bool UndoOBlockState(const uint256& block_hash);
/*  All or nothing as far as it can be known beforehand: the journal and every
 *  earlier value in it are read first, and if one cannot be (or a database is
 *  missing) nothing is changed. The journal is kept whenever the answer is
 *  false. The caller must then keep the block (DisconnectTip stops the node). */

/** Open / close the journal of a block. Between the two, the OJournal*
 *  functions record; outside, they do nothing. Opening a block that already
 *  has a journal (the block is connected a second time after an unclean stop)
 *  keeps the values noted the first time. */
void OJournalBegin(const uint256& block_hash);
void OJournalEnd();
/*  OJournalBegin throws when the block has a journal that cannot be read. */

/** Between these two, the OJournal* functions note without storing the
 *  journal, and OJournalStoreNoted stores it once (if something was noted).
 *  NO RECORD MAY BE WRITTEN BETWEEN THE TWO: an entry must be stored before
 *  its record is. Outside an open journal both do nothing. */
void OJournalNoteAhead();
void OJournalStoreNoted();
/** Test equipment: with false, OJournalNoteAhead does nothing, so every entry
 *  is stored right before its record (what the node does for a record that
 *  was not noted ahead). */
void OJournalNoteAheadForTesting(bool enabled);

/** Test equipment: make the n-th store of a journal from now fail the way the
 *  database does when it cannot write (it throws). 0 turns it off. */
void OJournalFailStoreForTesting(int nth);
/** Test equipment: how many times a journal was stored since the node started. */
int OJournalStoresForTesting();

/** Note the current value of a record, to be called before writing it. */
void OJournalUser(const std::string& user_key);
void OJournalWaterPrice(const uint256& measurement_id);
void OJournalExchangeRate(const uint256& measurement_id);
void OJournalInvite(const uint256& invite_id);
/** Issue #5: the stability state of a currency (earlier value, or that there was none). */
void OJournalCurrencyStatus(const std::string& currency);

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_O_BLOCK_UNDO_H
