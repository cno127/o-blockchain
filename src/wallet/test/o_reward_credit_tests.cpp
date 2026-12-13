// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// A wallet credited by a reward transaction that carries a large mint.
//
// Decided 13 December 2026: the amount of a mint has no limit. A share above
// 21 trillion O (MAX_MONEY, the most one output holds) is paid as several
// outputs of the reward transaction to the same recipient. The wallet refused
// any transaction that credited it with more than MAX_MONEY in total.

#include <addresstype.h>
#include <consensus/amount.h>
#include <key.h>
#include <key_io.h>
#include <node/context.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/transaction_identifier.h>
#include <wallet/receive.h>
#include <wallet/test/util.h>
#include <wallet/types.h>
#include <wallet/wallet.h>

#include <boost/test/unit_test.hpp>

#include <stdexcept>
#include <string>

namespace wallet {
BOOST_FIXTURE_TEST_SUITE(o_reward_credit_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(a_mint_paid_in_several_outputs_is_credited_whole)
{
    CKey key;
    key.MakeNewKey(true);
    CWallet keystore(m_node.chain.get(), "", CreateMockableWalletDatabase());
    CreateDescriptor(keystore, "pkh(" + EncodeSecret(key) + ")", true);
    const CScript mine{GetScriptForDestination(PKHash(key.GetPubKey()))};

    // A reward transaction: the miner's output, then three payments of 21 trillion O to this wallet.
    CMutableTransaction reward;
    reward.vin.emplace_back(COutPoint{});
    reward.vin[0].scriptSig = CScript() << 5 << OP_0;
    reward.vout.emplace_back(70'000, CScript() << OP_TRUE);
    for (int i = 0; i < 3; ++i) reward.vout.emplace_back(MAX_MONEY, mine);
    const CTransaction tx{reward};
    BOOST_REQUIRE(tx.IsCoinBase());

    CAmount credit{0};
    BOOST_CHECK_NO_THROW(credit = TxGetCredit(keystore, tx, ISMINE_SPENDABLE));
    BOOST_CHECK_EQUAL(credit, 3 * MAX_MONEY);
    // The same total where the wallet counts outputs to its own unlabelled keys (the desktop wallet's view).
    CAmount change{0};
    BOOST_CHECK_NO_THROW(change = TxGetChange(keystore, tx));
    BOOST_CHECK_EQUAL(change, 3 * MAX_MONEY);

    // An ordinary transaction keeps the inherited limit.
    CMutableTransaction ordinary{reward};
    ordinary.vin[0].prevout = COutPoint{Txid::FromUint256(uint256{1}), 0};
    BOOST_REQUIRE(!CTransaction{ordinary}.IsCoinBase());
    BOOST_CHECK_THROW(TxGetCredit(keystore, CTransaction{ordinary}, ISMINE_SPENDABLE), std::runtime_error);
}

BOOST_AUTO_TEST_SUITE_END()
} // namespace wallet
