// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_O_IDENTITY_DB_H
#define BITCOIN_CONSENSUS_O_IDENTITY_DB_H

#include <dbwrapper.h>
#include <consensus/brightid_integration.h>
#include <pubkey.h>
#include <sync.h>
#include <uint256.h>

#include <map>
#include <memory>
#include <optional>
#include <vector>
#include <string>

namespace OConsensus {

/** Database key prefixes for BrightID user data */
static constexpr uint8_t DB_BRIGHTID_USER = 'u';           // User data by BrightID address
static constexpr uint8_t DB_BRIGHTID_TO_O = 'b';           // BrightID address -> O address mapping
static constexpr uint8_t DB_O_TO_BRIGHTID = 'o';           // O address -> BrightID address mapping
static constexpr uint8_t DB_O_KEY_LEFT = 'k';              // O address an identity has left -> that identity
static constexpr uint8_t DB_ANONYMOUS_ID = 'a';            // BrightID address -> Anonymous ID
static constexpr uint8_t DB_ANONYMOUS_REP = 'r';           // Anonymous ID -> Reputation score
static constexpr uint8_t DB_BRIGHTID_STATS = 's';          // Statistics
static constexpr uint8_t DB_BRIGHTID_VERSION = 'v';        // Database version
static constexpr uint8_t DB_O_BLOCK_JOURNAL = 'z';         // Block hash -> journal of what the block wrote (issue #15)
static constexpr uint8_t DB_O_CURRENCY_STATUS = 'c';       // Currency code -> stability state of the currency (issue #5)

/** One user as the draws need it: the record, and the key linked to it (when there is one). */
struct IdentityUserRow {
    std::string user_key;
    VerifiedUser user;
    std::optional<std::string> o_address;
};

/** Identity User Database - Persistent storage for Proof of Personhood data
 *  Supports multiple identity providers: BrightID, KYC, WorldCoin, Idena, etc.
 *  Note: Legacy name "BrightID" kept in some internal fields for backward compatibility
 */
class CIdentityUserDB {
private:
    std::unique_ptr<CDBWrapper> m_db;
    mutable RecursiveMutex m_db_mutex;
    //! How many times the whole table of users was read (see UserTableScansForTesting).
    mutable uint64_t m_user_table_scans{0};
    //! The table of users as last read, and its users by birth currency. Both
    //! are dropped by every write that may change a user or a link (Commit).
    mutable std::shared_ptr<const std::vector<IdentityUserRow>> m_user_rows;
    mutable std::shared_ptr<const std::map<std::string, std::vector<CPubKey>>> m_users_by_currency;
    //! How many times the users were sorted by birth currency (see UserIndexBuildsForTesting).
    mutable uint64_t m_user_index_builds{0};

    //! Every write of this database goes through here. Unless the caller says
    //! the write touches no user and no link, what was read of the users is dropped.
    bool Commit(CDBBatch& batch, bool touches_users = true);
    
public:
    explicit CIdentityUserDB(size_t cache_size, bool memory_only = false, bool wipe_data = false);
    ~CIdentityUserDB();
    
    // ===== User Operations =====
    
    /** Write user data to database */
    bool WriteUser(const std::string& provider_address, const VerifiedUser& user);
    
    /** Read user data from database */
    std::optional<VerifiedUser> ReadUser(const std::string& provider_address) const;
    
    /** Check if user exists in database */
    bool HasUser(const std::string& provider_address) const;
    
    /** Erase user from database */
    bool EraseUser(const std::string& provider_address);

    // ===== Per-block journal (issue #15) =====

    /** Store / read / erase the journal of what a block wrote to the O databases */
    bool WriteBlockJournal(const uint256& block_hash, const std::vector<unsigned char>& journal);
    std::optional<std::vector<unsigned char>> ReadBlockJournal(const uint256& block_hash) const;
    bool EraseBlockJournal(const uint256& block_hash);
    //! Is a journal stored for this block, whether or not it can be read back?
    bool HasBlockJournal(const uint256& block_hash) const;

    // ===== Currency stability state (issue #5) =====

    /** Store / read / erase / list the serialized stability state of a currency */
    bool WriteCurrencyStatus(const std::string& currency, const std::vector<unsigned char>& status);
    std::optional<std::vector<unsigned char>> ReadCurrencyStatus(const std::string& currency) const;
    bool EraseCurrencyStatus(const std::string& currency);
    std::vector<std::pair<std::string, std::vector<unsigned char>>> ListCurrencyStatus() const;

    /** Hash of every record of the database (tests: nothing left behind) */
    uint256 GetStateHash() const;
    
    /** Update user status */
    bool UpdateUserStatus(const std::string& provider_address, BrightIDStatus status);
    
    /** Update user trust score */
    bool UpdateTrustScore(const std::string& provider_address, double trust_score);
    
    // ===== Address Mapping Operations =====
    
    /** Link provider address to O address */
    bool LinkAddresses(const std::string& provider_address, const std::string& o_address);
    
    /** Unlink provider address from O address */
    bool UnlinkAddresses(const std::string& provider_address);

    /** Has an identity left this key? Such a key is never accepted again, for
     *  any identity (decided 17 December 2026). LinkAddresses writes the mark
     *  when it replaces the key of a user, and removes it when the user is
     *  linked to that key again, which only the undo of a block does. */
    bool IsKeyLeft(const std::string& o_address) const;
    
    /** Get O address for provider address */
    std::optional<std::string> GetOAddress(const std::string& provider_address) const;
    
    /** Get BrightID address for O address */
    std::optional<std::string> GetBrightIDAddress(const std::string& o_address) const;
    
    // ===== Anonymous ID Operations =====
    
    /** Store anonymous ID mapping */
    bool WriteAnonymousID(const std::string& provider_address, const std::string& anonymous_id);
    
    /** Get anonymous ID for provider address */
    std::optional<std::string> GetAnonymousID(const std::string& provider_address) const;
    
    /** Write anonymous reputation */
    bool WriteAnonymousReputation(const std::string& anonymous_id, double reputation);
    
    /** Get anonymous reputation */
    std::optional<double> GetAnonymousReputation(const std::string& anonymous_id) const;
    
    /** Erase anonymous data */
    bool EraseAnonymousData(const std::string& provider_address);
    
    // ===== Batch Operations =====
    
    /** Get all verified users */
    std::vector<VerifiedUser> GetVerifiedUsers() const;
    
    /** Get all active users */
    std::vector<VerifiedUser> GetActiveUsers() const;
    
    /** Get users by status */
    std::vector<VerifiedUser> GetUsersByStatus(BrightIDStatus status) const;
    
    /** Get all users (for iteration/migration) */
    std::vector<std::pair<std::string, VerifiedUser>> GetAllUsers() const;
    
    /** Batch write multiple users */
    bool BatchWriteUsers(const std::vector<std::pair<std::string, VerifiedUser>>& batch);
    
    /** Batch erase multiple users */
    bool BatchEraseUsers(const std::vector<std::string>& provider_addresses);
    
    // ===== Query Operations =====
    
    /** Find users by verification method */
    std::vector<std::string> FindUsersByMethod(BrightIDVerificationMethod method) const;
    
    /** Find users with trust score above threshold */
    std::vector<std::string> FindUsersByTrustScore(double min_score) const;
    
    /** Find users verified after timestamp */
    std::vector<std::string> FindUsersAfterTimestamp(int64_t timestamp) const;
    
    /** Find users expiring soon */
    std::vector<std::string> FindExpiringUsers(int64_t days_until_expiry) const;
    
    /** Find users by birth currency (for stabilization rewards) */
    std::vector<CPubKey> FindUsersByBirthCurrency(const std::string& birth_currency) const;

    /** Every user with its linked key, in the order of the table. Read once and
     *  kept until a user or a link is written: the pools of the invitations and
     *  the recipients of a mint are computed several times per block from the
     *  same users. The answer stays valid, unchanged, after later writes. */
    std::shared_ptr<const std::vector<IdentityUserRow>> UserRows() const;

    /** Test equipment: how many times the whole table of users was read since this database was opened. */
    uint64_t UserTableScansForTesting() const;
    /** Test equipment: how many times the users were sorted by birth currency since this database was opened. */
    uint64_t UserIndexBuildsForTesting() const;
    
    /** Get birth currency for a user by their public key (for measurement rewards) */
    std::optional<std::string> GetBirthCurrencyByPubKey(const CPubKey& pubkey) const;
    
    // ===== Statistics =====
    
    /** Get total number of users in database */
    size_t GetUserCount() const;
    
    /** Get verified user count */
    size_t GetVerifiedUserCount() const;
    
    /** Get active user count */
    size_t GetActiveUserCount() const;
    
    /** Get users by status count */
    std::map<BrightIDStatus, size_t> GetUserCountByStatus() const;
    
    /** Get average trust score */
    double GetAverageTrustScore() const;
    
    // ===== Maintenance =====
    
    /** Prune expired users before cutoff timestamp */
    bool PruneExpiredUsers(int64_t cutoff_timestamp);
    
    /** Prune inactive users (not active for specified days) */
    bool PruneInactiveUsers(int64_t inactive_days);
    
    /** Compact the database */
    void Compact();
    
    /** Get database size estimate */
    size_t EstimateSize() const;
    
    /** Get database path */
    std::optional<fs::path> StoragePath() const;
    
    // ===== Backup/Restore =====
    
    /** Export all users to file (for backup) */
    bool ExportUsers(const fs::path& export_path) const;
    
    /** Import users from file (for restore) */
    bool ImportUsers(const fs::path& import_path);
    
    /** Verify database integrity */
    bool VerifyIntegrity() const;
};

/** Global BrightID user database instance */
extern std::unique_ptr<CIdentityUserDB> g_brightid_db;

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_O_BRIGHTID_DB_H

