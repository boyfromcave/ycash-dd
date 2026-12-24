// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

// The wait of a send for the wallet notifier (WaitForWalletNotified). A validation interface that blocks
// inside the notification of a block holds ThreadNotifyWallets back, so nothing here depends on its timing.

#include "chainparams.h"
#include "consensus/validation.h"
#include "core_io.h"
#include "key_io.h"
#include "main.h"
#include "rpc/server.h"
#include "test/test_bitcoin.h"
#include "transaction_builder.h"
#include "txmempool.h"
#include "util.h"
#include "utiltest.h"
#include "validationinterface.h"
#include "wallet/asyncrpcoperation_mergetoaddress.h"
#include "wallet/asyncrpcoperation_sendmany.h"
#include "wallet/asyncrpcoperation_shieldcoinbase.h"
#include "wallet/db.h"
#include "wallet/wallet.h"
#include "wallet/walletdb.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>

#include <boost/signals2/connection.hpp>
#include <boost/test/unit_test.hpp>
#include <boost/thread.hpp>

extern std::atomic<bool> fTestShutdownRequested;   // test_bitcoin.cpp
extern std::function<void()> testOnShutdownPoll;    // test_bitcoin.cpp; the wait reads the shutdown flag at each poll

namespace {

typedef std::chrono::steady_clock Clock;
const std::string UNLOCK_NEEDED = "Please enter the wallet passphrase";

/** Blocks the notifier at the first transaction of a connected block until Release(). */
class HoldNotifier : public CValidationInterface
{
    std::mutex mutex;
    std::condition_variable cond;
    bool held = false;
    bool released = false;
    bool disconnected = false;
    bool holdDisconnects = false;

protected:
    void SyncTransaction(const CTransaction& tx, const CBlock* pblock, const int nHeight) override
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (pblock == nullptr) {   // a disconnected block's transaction: the mempool is empty in these tests
            disconnected = true;
            cond.notify_all();
            if (holdDisconnects) cond.wait(lock, [this] { return released; });
            return;
        }
        held = true;
        cond.notify_all();
        cond.wait(lock, [this] { return released; });
    }

public:
    bool WaitHeld()
    {
        std::unique_lock<std::mutex> lock(mutex);
        return cond.wait_for(lock, std::chrono::seconds(60), [this] { return held; });
    }
    bool WaitDisconnected()
    {
        std::unique_lock<std::mutex> lock(mutex);
        return cond.wait_for(lock, std::chrono::seconds(60), [this] { return disconnected; });
    }
    /** Hold the next block too, or already the next block that is disconnected. */
    void Rearm(bool disconnects = false)
    {
        std::lock_guard<std::mutex> lock(mutex);
        held = released = disconnected = false;
        holdDisconnects = disconnects;
    }
    void Release()
    {
        std::lock_guard<std::mutex> lock(mutex);
        released = true;
        cond.notify_all();
    }
};

/** A wallet that locks just before it reads a key, once, as the timer of walletpassphrase can (it takes no cs_wallet). */
class LocksAtRead : public CWallet
{
public:
    enum Read { NONE, TRANSPARENT, SAPLING, SPROUT, NEW_KEY, PQ };
    mutable std::atomic<Read> lockAt{NONE};
    mutable std::atomic<int> nSkip{0};   // reads of that kind that come first
    using CWallet::CWallet;
    void Step(Read read) const
    {
        if (lockAt != read || nSkip-- > 0) return;
        nSkip = 0;
        Read expected = read;
        if (lockAt.compare_exchange_strong(expected, NONE)) const_cast<LocksAtRead*>(this)->Lock();
    }
    bool GetKey(const CKeyID& id, CKey& keyOut) const override
    {
        Step(TRANSPARENT);
        return CWallet::GetKey(id, keyOut);
    }
    bool GetPQKey(const CPQKeyID& id, CPQKey& keyOut) const override
    {
        Step(PQ);
        return CWallet::GetPQKey(id, keyOut);
    }
    bool GetSaplingSpendingKey(const libzcash::SaplingExtendedFullViewingKey& extfvk,
                               libzcash::SaplingExtendedSpendingKey& skOut) const override
    {
        Step(SAPLING);
        return CWallet::GetSaplingSpendingKey(extfvk, skOut);
    }
    bool GetSproutSpendingKey(const libzcash::SproutPaymentAddress& address, libzcash::SproutSpendingKey& skOut) const override
    {
        Step(SPROUT);
        return CWallet::GetSproutSpendingKey(address, skOut);
    }
    bool AddKeyPubKey(const CKey& secret, const CPubKey& pubkey) override
    {
        Step(NEW_KEY);
        return CWallet::AddKeyPubKey(secret, pubkey);
    }
};

/** Regtest, 101 blocks, an encrypted wallet without coins, and the notifier held at block 101. */
struct HeldNotifierSetup : public TestChain100Setup
{
    const SecureString pass = "hello";
    CKeyID key;
    std::string taddr;   // of key
    HoldNotifier hold;
    LocksAtRead* wallet;   // pwalletMain
    boost::thread notifier;
    fs::path cwd = fs::current_path();

    HeldNotifierSetup()
    {
        bitdb.MakeMock();
        bool fFirstRun;
        pwalletMain = wallet = new LocksAtRead("notify_wait_test.dat");
        pwalletMain->LoadWallet(fFirstRun);
        RegisterWalletRPCCommands(tableRPC);
        {
            LOCK2(cs_main, pwalletMain->cs_wallet);
            key = pwalletMain->GenerateNewKey().GetID();   // Unlock() checks the passphrase on a key
        }
        fs::current_path(GetArg("-datadir", ""));
        BOOST_REQUIRE(pwalletMain->EncryptWallet(pass));
        BOOST_REQUIRE(pwalletMain->IsLocked());
        taddr = KeyIO(Params()).EncodeDestination(key);

        RegisterValidationInterface(&hold);
        notifier = boost::thread(&ThreadNotifyWallets, chainActive.Tip());
        while (!WaitForWalletNotified()) MilliSleep(10);   // false until the thread runs
        CreateAndProcessBlock({}, CScript() << OP_TRUE);
        BOOST_REQUIRE(hold.WaitHeld());
    }

    ~HeldNotifierSetup()
    {
        hold.Release();
        notifier.interrupt();
        notifier.join();
        UnregisterValidationInterface(&hold);
        delete pwalletMain;
        pwalletMain = nullptr;
        bitdb.Flush(true);
        bitdb.Reset();
        fs::current_path(cwd);
    }

    /** A coin of key or of script, confirmed 52 times in the wallet's view. */
    COutPoint AddCoin(CAmount value, const CScript& script = CScript())
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        CMutableTransaction mtx;
        mtx.vin.push_back(CTxIn(COutPoint(GetRandHash(), 0)));
        mtx.vout.push_back(CTxOut(value, script.empty() ? GetScriptForDestination(key) : script));
        return COutPoint(AddConfirmed(CWalletTx(pwalletMain, CTransaction(mtx))), 0);
    }

    uint256 AddConfirmed(CWalletTx wtx)
    {
        wtx.hashBlock = chainActive[50]->GetBlockHash();
        wtx.nIndex = 0;
        wtx.fMerkleVerified = true;
        CWalletDB walletdb(pwalletMain->strWalletFile);
        BOOST_REQUIRE(pwalletMain->AddToWallet(wtx, false, &walletdb));
        return wtx.GetHash();
    }

    bool Unlock()
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        return pwalletMain->Unlock(pass);
    }
};

UniValue Arr(std::initializer_list<UniValue> items)
{
    UniValue a(UniValue::VARR);
    for (const UniValue& v : items) a.push_back(v);
    return a;
}

UniValue Num(const std::string& s) { return UniValue(UniValue::VNUM, s); }

CBlockIndex* InvalidateTip()
{
    LOCK(cs_main);
    CBlockIndex* pindex = chainActive.Tip();
    pindex->nCachedBranchId = CurrentEpochBranchId(pindex->nHeight, Params().GetConsensus());   // the block index is not loaded here
    CValidationState state;
    BOOST_REQUIRE(InvalidateBlock(state, Params(), pindex));
    return pindex;
}

/** The error message of the call, or "" if it succeeds. */
std::string Error(const std::string& method, const UniValue& params)
{
    try {
        tableRPC[method]->actor(params, false);
        return "";
    } catch (const UniValue& e) {
        return find_value(e, "message").get_str();
    } catch (const std::exception& e) {
        return std::string("exception: ") + e.what();
    }
}

/** Counts the polls of WaitForWalletNotified while it lives, and calls onPoll at each. */
struct Polls
{
    std::atomic<int> n{0};
    explicit Polls(std::function<void()> onPoll = nullptr)
    {
        testOnShutdownPoll = [this, onPoll] { n++; if (onPoll) onPoll(); };
    }
    ~Polls() { testOnShutdownPoll = nullptr; }
};

/** Locks the wallet from another thread, holding both locks. False if a caller keeps one of them for 20 s. */
bool LockWalletUnderBothLocks()
{
    return std::async(std::launch::async, [] {
        for (int i = 0; i < 400; i++) {
            {
                TRY_LOCK(cs_main, lockMain);
                if (lockMain) {
                    TRY_LOCK(pwalletMain->cs_wallet, lockWallet);
                    if (lockWallet) return pwalletMain->Lock();
                }
            }
            MilliSleep(50);
        }
        return false;
    }).get();
}

/** The wallet locks while a transaction is committed. */
struct LocksInCommit
{
    boost::signals2::scoped_connection connection{pwalletMain->NotifyTransactionChanged.connect(
        [](CWallet* w, const uint256&, ChangeType) { w->Lock(); })};
};

/** The code of the error the step ends with, or 0. */
int ErrorCode(const std::function<void()>& step)
{
    try {
        step();
        return 0;
    } catch (const UniValue& e) {
        return find_value(e, "code").get_int();
    }
}

bool Contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

/** The notifier is held and the wallet locked: the operation waits, then asks for the passphrase. */
void CheckOperationWaits(std::shared_ptr<AsyncRPCOperation> operation)
{
    const auto start = Clock::now();
    operation->main();
    BOOST_CHECK(Clock::now() - start >= std::chrono::milliseconds(WALLET_NOTIFIED_TIMEOUT_MILLIS));
    BOOST_CHECK(operation->isFailed());
    BOOST_CHECK_MESSAGE(Contains(operation->getErrorMessage(), UNLOCK_NEEDED), operation->getErrorMessage());
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(notify_wait_tests, HeldNotifierSetup)

BOOST_AUTO_TEST_CASE(wait_is_bounded)
{
    const auto start = Clock::now();
    BOOST_CHECK(!WaitForWalletNotified(300));
    BOOST_CHECK(Clock::now() - start >= std::chrono::milliseconds(300));

    hold.Release();
    BOOST_CHECK(WaitForWalletNotified(60000));

    // The notifier ends (shutdown): nothing to wait for.
    notifier.interrupt();
    notifier.join();
    BOOST_CHECK(!WaitForWalletNotified(60000));
}

BOOST_AUTO_TEST_CASE(shutdown_ends_the_wait)
{
    std::future<bool> wait = std::async(std::launch::async, WaitForWalletNotified, 60000);
    BOOST_CHECK(wait.wait_for(std::chrono::milliseconds(300)) == std::future_status::timeout);
    fTestShutdownRequested = true;
    BOOST_CHECK(wait.wait_for(std::chrono::seconds(20)) == std::future_status::ready);
    fTestShutdownRequested = false;
    hold.Release();
    BOOST_CHECK(!wait.get());
}

BOOST_AUTO_TEST_CASE(reorganisation_ends_the_wait)
{
    std::future<bool> wait = std::async(std::launch::async, WaitForWalletNotified, 60000);
    BOOST_CHECK(wait.wait_for(std::chrono::milliseconds(300)) == std::future_status::timeout);
    InvalidateTip();
    BOOST_CHECK(wait.wait_for(std::chrono::seconds(20)) == std::future_status::ready);
    BOOST_CHECK(WaitForWalletNotified(300));   // the tip is block 100 again
    hold.Release();
    BOOST_CHECK(!wait.get());
}

BOOST_AUTO_TEST_CASE(a_disconnected_block_is_no_longer_known)
{
    hold.Release();
    BOOST_REQUIRE(WaitForWalletNotified(60000));
    CBlockIndex* pindex = InvalidateTip();
    BOOST_REQUIRE(hold.WaitDisconnected());
    hold.Rearm();
    CValidationState state;
    {
        LOCK(cs_main);
        BOOST_REQUIRE(ReconsiderBlock(state, pindex));
    }
    BOOST_REQUIRE(ActivateBestChain(state, Params()));
    BOOST_REQUIRE(hold.WaitHeld());
    BOOST_CHECK(!WaitForWalletNotified(300));
    hold.Release();
    BOOST_CHECK(WaitForWalletNotified(60000));
}

BOOST_AUTO_TEST_CASE(a_block_of_the_same_height_is_not_the_tip)
{
    hold.Release();
    BOOST_REQUIRE(WaitForWalletNotified(60000));
    // The notifier stays at the old block 101 while the chain has another one.
    hold.Rearm(true);
    CBlockIndex* pindexOld = InvalidateTip();
    BOOST_REQUIRE(hold.WaitDisconnected());
    CreateAndProcessBlock({}, CScript() << OP_TRUE << OP_DROP << OP_TRUE);
    {
        LOCK(cs_main);
        BOOST_REQUIRE_EQUAL(chainActive.Height(), pindexOld->nHeight);
        BOOST_REQUIRE(chainActive.Tip() != pindexOld);
    }
    BOOST_CHECK(!WaitForWalletNotified(300));
    hold.Release();
    BOOST_CHECK(WaitForWalletNotified(60000));
}

BOOST_AUTO_TEST_CASE(coin_of_an_unconfirmed_transaction_is_not_spent)
{
    // The coin's transaction is in the mempool, so never in the coin set. Its spender is in the wallet, but in neither
    // the mempool nor a block: the coin can be spent again.
    CMutableTransaction parent, child;
    parent.vin.push_back(CTxIn(COutPoint(uint256S("0x55"), 0)));
    parent.vout.push_back(CTxOut(COIN, GetScriptForDestination(key)));
    const CTransaction tx(parent);
    child.vin.push_back(CTxIn(COutPoint(tx.GetHash(), 0)));
    child.vout.push_back(CTxOut(COIN, GetScriptForDestination(key)));
    LOCK2(cs_main, pwalletMain->cs_wallet);
    LOCK(mempool.cs);
    CWalletDB walletdb(pwalletMain->strWalletFile);
    BOOST_REQUIRE(pwalletMain->AddToWallet(CWalletTx(pwalletMain, CTransaction(child)), false, &walletdb));
    TestMemPoolEntryHelper entry;
    mempool.addUnchecked(tx.GetHash(), entry.FromTx(parent));
    BOOST_CHECK(!pwalletMain->IsSpent(tx.GetHash(), 0));
    std::list<CTransaction> removed;
    mempool.remove(tx, removed);   // not clear(): the notifier reads the recently added ones
    BOOST_CHECK(pwalletMain->IsSpent(tx.GetHash(), 0));
}

BOOST_AUTO_TEST_CASE(sprout_note_spent_before_the_notification)
{
    // The spender is in the wallet, but in neither the mempool nor a block the wallet knows.
    CMutableTransaction mtx;
    mtx.nVersion = 2;
    JSDescription js;
    js.nullifiers[0] = uint256S("0x51");
    js.nullifiers[1] = uint256S("0x52");
    mtx.vJoinSplit.push_back(js);
    const CTransaction tx(mtx);
    LOCK2(cs_main, pwalletMain->cs_wallet);
    CWalletDB walletdb(pwalletMain->strWalletFile);
    BOOST_REQUIRE(pwalletMain->AddToWallet(CWalletTx(pwalletMain, tx), false, &walletdb));
    BOOST_CHECK(!pwalletMain->IsSproutSpent(js.nullifiers[0]));
    pcoinsTip->SetNullifiers(tx, true);
    BOOST_CHECK(pwalletMain->IsSproutSpent(js.nullifiers[0]));
    BOOST_CHECK(!pwalletMain->IsSproutSpent(uint256S("0x53")));
    pcoinsTip->SetNullifiers(tx, false);
}

BOOST_AUTO_TEST_CASE(locked_wallet_does_not_wait)
{
    UniValue amounts(UniValue::VOBJ);
    amounts.pushKV(taddr, Num("1"));
    Polls polls;
    BOOST_CHECK(Contains(Error("sendtoaddress", Arr({taddr, Num("1")})), UNLOCK_NEEDED));
    BOOST_CHECK(Contains(Error("sendfrom", Arr({"", taddr, Num("1")})), UNLOCK_NEEDED));
    BOOST_CHECK(Contains(Error("sendmany", Arr({"", amounts})), UNLOCK_NEEDED));
    BOOST_CHECK_EQUAL(polls.n, 0);
}

BOOST_AUTO_TEST_CASE(every_send_waits_without_locks_and_checks_the_lock_again)
{
    UniValue amounts(UniValue::VOBJ);
    amounts.pushKV(taddr, Num("1"));
    UniValue recipient(UniValue::VOBJ);
    recipient.pushKV("address", taddr);
    recipient.pushKV("amount", Num("1"));
    std::vector<std::pair<std::string, UniValue>> calls = {
        {"sendtoaddress", Arr({taddr, Num("1")})},
        {"sendfrom", Arr({"", taddr, Num("1")})},
        {"sendmany", Arr({"", amounts})},
        {"z_sendmany", Arr({"ANY_TADDR", Arr({recipient})})},
        {"z_shieldcoinbase", Arr({"*", taddr})},
        {"z_mergetoaddress", Arr({Arr({"ANY_TADDR"}), taddr})},
    };
    CMutableTransaction mtx;
    mtx.vout.push_back(CTxOut(COIN, GetScriptForDestination(key)));

    calls.push_back({"fundrawtransaction", Arr({EncodeHexTx(CTransaction(mtx))})});

    for (const auto& c : calls) {
        // At the first poll both locks are free, the wallet locks, and the wait ends.
        BOOST_REQUIRE(Unlock());
        bool locked = false;
        Polls polls([&] {
            if (polls.n > 1) return;
            locked = LockWalletUnderBothLocks();
            fTestShutdownRequested = true;
        });
        const std::string error = Error(c.first, c.second);
        fTestShutdownRequested = false;
        BOOST_CHECK_MESSAGE(polls.n > 0, c.first << " does not wait");
        BOOST_CHECK_MESSAGE(locked, c.first << " holds a lock while it waits");
        BOOST_CHECK_MESSAGE(Contains(error, c.first == "fundrawtransaction" ? "nsufficient funds" : UNLOCK_NEEDED), c.first << ": " << error);
    }
}

BOOST_AUTO_TEST_CASE(benchmark_does_not_wait)
{
    // zcbenchmark holds cs_main: a wait there would hold the notifier back.
    BOOST_REQUIRE(Unlock());
    Polls polls;
    const std::string error = Error("zcbenchmark", Arr({"sendtoaddress", 1, Num("1")}));
    BOOST_CHECK_MESSAGE(Contains(error, "nsufficient funds"), error);
    BOOST_CHECK_EQUAL(polls.n, 0);
}

BOOST_AUTO_TEST_CASE(operations_check_the_lock_after_their_wait)
{
    {
        LOCK(cs_main);
        const int next = chainActive.Height() + 1;
        UpdateNetworkUpgradeParameters(Consensus::UPGRADE_OVERWINTER, next);
        UpdateNetworkUpgradeParameters(Consensus::UPGRADE_SAPLING, next);
    }
    // Not through z_sendmany: that would leave an id in the process-wide operation queue.
    CMutableTransaction mtx = CreateNewContextualCMutableTransaction(Params().GetConsensus(), 102);
    CheckOperationWaits(std::shared_ptr<AsyncRPCOperation>(new AsyncRPCOperation_sendmany(
        std::nullopt, mtx, taddr, {SendManyRecipient(taddr, COIN, "")}, {}, 1)));
    CheckOperationWaits(std::make_shared<AsyncRPCOperation_mergetoaddress>(
        std::nullopt, mtx, std::vector<MergeToAddressInputUTXO>{{COutPoint(uint256S("0x54"), 0), COIN, GetScriptForDestination(key)}},
        std::vector<MergeToAddressInputSproutNote>(), std::vector<MergeToAddressInputSaplingNote>(),
        MergeToAddressRecipient(taddr, ""), 1));
    // With a builder the operation has no other check of the lock.
    CheckOperationWaits(std::make_shared<AsyncRPCOperation_mergetoaddress>(
        TransactionBuilder(Params().GetConsensus(), 102, pwalletMain), mtx,
        std::vector<MergeToAddressInputUTXO>{{COutPoint(uint256S("0x54"), 0), COIN, GetScriptForDestination(key)}},
        std::vector<MergeToAddressInputSproutNote>(), std::vector<MergeToAddressInputSaplingNote>(),
        MergeToAddressRecipient(taddr, ""), 1));

    UpdateNetworkUpgradeParameters(Consensus::UPGRADE_OVERWINTER, Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT);
    UpdateNetworkUpgradeParameters(Consensus::UPGRADE_SAPLING, Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT);
}

/** The wallet locks inside z_sendmany, before the operation reads the key of its Sapling or Sprout address. */
BOOST_AUTO_TEST_CASE(a_lock_before_the_key_is_read_is_an_error)
{
    hold.Release();
    BOOST_REQUIRE(Unlock());
    std::vector<std::string> from;
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        if (!pwalletMain->HaveHDSeed()) pwalletMain->GenerateNewSeed();
        from.push_back(KeyIO(Params()).EncodePaymentAddress(pwalletMain->GenerateNewSaplingZKey()));
        from.push_back(KeyIO(Params()).EncodePaymentAddress(pwalletMain->GenerateNewSproutZKey()));
    }
    BOOST_REQUIRE(pwalletMain->Lock());
    // The seed, which the outgoing viewing key of a transparent source comes from
    try {
        (void)pwalletMain->GetHDSeedForRPC();
        BOOST_ERROR("no error");
    } catch (const UniValue& e) {
        BOOST_CHECK_EQUAL(find_value(e, "code").get_int(), RPC_WALLET_UNLOCK_NEEDED);
    }
    for (const std::string& address : from) {
        try {
            AsyncRPCOperation_sendmany(std::nullopt, CMutableTransaction(), address, {SendManyRecipient(taddr, COIN, "")}, {}, 1);
            BOOST_ERROR("no error");
        } catch (const UniValue& e) {
            BOOST_CHECK_EQUAL(find_value(e, "code").get_int(), RPC_WALLET_UNLOCK_NEEDED);
            BOOST_CHECK(Contains(find_value(e, "message").get_str(), "The wallet was locked"));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_send_that_cannot_sign_asks_for_the_passphrase)
{
    hold.Release();
    BOOST_REQUIRE(WaitForWalletNotified(60000));
    COutPoint coin = AddCoin(2 * COIN);
    UniValue amounts(UniValue::VOBJ);
    amounts.pushKV(taddr, Num("1"));
    const auto transactions = [] {
        LOCK(pwalletMain->cs_wallet);
        return pwalletMain->mapWallet.size();
    };
    const size_t before = transactions();
    // An unlocked wallet keeps the error of the step: its only coin is reserved.
    BOOST_REQUIRE(Unlock());
    {
        LOCK(pwalletMain->cs_wallet);
        pwalletMain->LockCoin(coin);
    }
    BOOST_CHECK_EQUAL(ErrorCode([&] { tableRPC["sendtoaddress"]->actor(Arr({taddr, Num("1")}), false); }), RPC_WALLET_ERROR);
    BOOST_CHECK_EQUAL(ErrorCode([&] { tableRPC["sendmany"]->actor(Arr({"", amounts}), false); }), RPC_WALLET_INSUFFICIENT_FUNDS);
    {
        LOCK(pwalletMain->cs_wallet);
        pwalletMain->UnlockCoin(coin);
    }
    // At the signature, then at the top-up of the key pool for the change key
    for (const LocksAtRead::Read read : {LocksAtRead::TRANSPARENT, LocksAtRead::NEW_KEY}) {
        if (read == LocksAtRead::NEW_KEY) mapArgs["-keypool"] = strprintf("%d", GetArg("-keypool", DEFAULT_KEYPOOL_SIZE) + 5);
        for (const bool many : {false, true}) {
            BOOST_REQUIRE(Unlock());
            wallet->lockAt = read;
            BOOST_CHECK_EQUAL(ErrorCode([&] {
                many ? tableRPC["sendmany"]->actor(Arr({"", amounts}), false)
                     : tableRPC["sendtoaddress"]->actor(Arr({taddr, Num("1")}), false);
            }), RPC_WALLET_UNLOCK_NEEDED);
            BOOST_CHECK(wallet->lockAt == LocksAtRead::NONE);
            BOOST_CHECK(pwalletMain->IsLocked());
        }
    }
    mapArgs.erase("-keypool");
    BOOST_CHECK_EQUAL(transactions(), before);
}

/** A merge that fails after its inputs were locked: the wallet locks at the signature, or a note has no witness. */
BOOST_AUTO_TEST_CASE(a_failed_merge_leaves_nothing_locked)
{
    hold.Release();
    BOOST_REQUIRE(WaitForWalletNotified(60000));
    {
        LOCK(cs_main);
        UpdateNetworkUpgradeParameters(Consensus::UPGRADE_OVERWINTER, chainActive.Height() + 1);
        UpdateNetworkUpgradeParameters(Consensus::UPGRADE_SAPLING, chainActive.Height() + 1);
    }
    BOOST_REQUIRE(Unlock());
    const COutPoint coin = AddCoin(COIN);
    const SaplingOutPoint noteId(uint256S("0x61"), 0);
    libzcash::SaplingPaymentAddress sapling;
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        sapling = pwalletMain->GenerateNewSaplingZKey();
    }
    for (const bool withNote : {false, true}) {
        BOOST_REQUIRE(Unlock());
        std::vector<MergeToAddressInputSaplingNote> notes;
        if (withNote) {
            LOCK2(cs_main, pwalletMain->cs_wallet);
            libzcash::SaplingExtendedSpendingKey extsk;
            BOOST_REQUIRE(pwalletMain->GetSaplingExtendedSpendingKey(sapling, extsk));
            notes.emplace_back(noteId, libzcash::SaplingNote(sapling, COIN, libzcash::Zip212Enabled::BeforeZip212), COIN, extsk.expsk);
        }
        const auto operation = std::make_shared<AsyncRPCOperation_mergetoaddress>(
            TransactionBuilder(Params().GetConsensus(), 102, pwalletMain), CMutableTransaction(),
            std::vector<MergeToAddressInputUTXO>{{coin, COIN, GetScriptForDestination(key)}},
            std::vector<MergeToAddressInputSproutNote>(), notes, MergeToAddressRecipient(taddr, ""), 1);
        const auto locked = [&] {
            LOCK2(cs_main, pwalletMain->cs_wallet);
            return std::make_pair(pwalletMain->IsLockedCoin(coin.hash, 0), pwalletMain->IsLockedNote(noteId));
        };
        BOOST_CHECK(locked() == std::make_pair(true, withNote));
        if (!withNote) wallet->lockAt = LocksAtRead::TRANSPARENT;
        operation->main();
        BOOST_CHECK(operation->isFailed());
        BOOST_CHECK(wallet->lockAt == LocksAtRead::NONE);
        BOOST_CHECK_MESSAGE(Contains(operation->getErrorMessage(), withNote ? "itness" : UNLOCK_NEEDED), operation->getErrorMessage());
        BOOST_CHECK_EQUAL(operation->getErrorCode(), withNote ? RPC_WALLET_ERROR : RPC_WALLET_UNLOCK_NEEDED);
        BOOST_CHECK(locked() == std::make_pair(false, false));
    }
    UpdateNetworkUpgradeParameters(Consensus::UPGRADE_OVERWINTER, Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT);
    UpdateNetworkUpgradeParameters(Consensus::UPGRADE_SAPLING, Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT);
}

/**
 * The operations of z_sendmany, z_mergetoaddress and z_shieldcoinbase end with the unlock error wherever the wallet locks
 * before the commit, and with their own error once the commit began.
 */
BOOST_AUTO_TEST_CASE(an_operation_reports_the_lock_until_it_commits)
{
    hold.Release();
    BOOST_REQUIRE(WaitForWalletNotified(60000));
    {
        LOCK(cs_main);
        for (const auto upgrade : {Consensus::UPGRADE_OVERWINTER, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_PQREADY})
            UpdateNetworkUpgradeParameters(upgrade, chainActive.Height() + 1);
    }
    pwalletMain->SetBroadcastTransactions(true);
    BOOST_REQUIRE(Unlock());
    CPQKeyID pq;
    std::string pqaddr, zaddr;
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        if (!pwalletMain->HaveHDSeed()) pwalletMain->GenerateNewSeed();
        BOOST_REQUIRE(pwalletMain->GetNewPQKey(1, pq));
        pqaddr = KeyIO(Params()).EncodeDestination(pq);
        zaddr = KeyIO(Params()).EncodePaymentAddress(pwalletMain->GenerateNewSaplingZKey());
    }
    typedef std::function<std::shared_ptr<AsyncRPCOperation>()> Make;
    const auto builder = [] { return TransactionBuilder(Params().GetConsensus(), 102, pwalletMain); };
    const auto contextual = [] { return CreateNewContextualCMutableTransaction(Params().GetConsensus(), 102); };
    const Make sendmany = [&] {
        AddCoin(2 * COIN);
        return std::make_shared<AsyncRPCOperation_sendmany>(builder(), contextual(), taddr,
            std::vector<SendManyRecipient>{SendManyRecipient(taddr, COIN, "")}, std::vector<SendManyRecipient>(), 1);
    };
    const auto mergeOf = [&](const std::vector<COutPoint>& coins, const CScript& script) {
        std::vector<MergeToAddressInputUTXO> inputs;
        for (const COutPoint& c : coins) inputs.emplace_back(c, COIN, script);
        return std::make_shared<AsyncRPCOperation_mergetoaddress>(builder(), contextual(), inputs,
            std::vector<MergeToAddressInputSproutNote>(), std::vector<MergeToAddressInputSaplingNote>(), MergeToAddressRecipient(taddr, ""));
    };
    const Make merge = [&] { return mergeOf({AddCoin(COIN)}, GetScriptForDestination(key)); };
    const Make shield = [&] {
        const COutPoint coin = AddCoin(COIN);
        return std::make_shared<AsyncRPCOperation_shieldcoinbase>(builder(), contextual(),
            std::vector<ShieldCoinbaseUTXO>{{coin.hash, (int)coin.n, GetScriptForDestination(key), COIN}}, zaddr);
    };
    const Make sendmanyPQ = [&] {
        for (int i = 0; i < 2; i++) AddCoin(COIN, GetScriptForPQKey(pq));
        return std::make_shared<AsyncRPCOperation_sendmany>(builder(), contextual(), pqaddr,
            std::vector<SendManyRecipient>{SendManyRecipient(taddr, 3 * COIN / 2, "")}, std::vector<SendManyRecipient>(), 1);
    };
    const Make mergePQ = [&] {
        return mergeOf({AddCoin(COIN, GetScriptForPQKey(pq)), AddCoin(COIN, GetScriptForPQKey(pq))}, GetScriptForPQKey(pq));
    };
    const auto fails = [&](const std::shared_ptr<AsyncRPCOperation>& operation, int code) {
        operation->main();
        BOOST_CHECK(operation->isFailed());
        BOOST_CHECK_MESSAGE(operation->getErrorCode() == code, operation->getErrorCode() << ": " << operation->getErrorMessage());
        BOOST_CHECK(wallet->lockAt == LocksAtRead::NONE);
        BOOST_CHECK_MESSAGE(pwalletMain->IsLocked(), operation->getErrorMessage());
        std::vector<COutPoint> locked;
        LOCK2(cs_main, pwalletMain->cs_wallet);
        pwalletMain->ListLockedCoins(locked);
        BOOST_CHECK(locked.empty());
    };
    for (const auto& make : {sendmany, merge, shield}) {
        BOOST_REQUIRE(Unlock());
        {
            // The mempool does not know the coin and refuses the transaction, which the wallet already holds.
            const auto operation = make();
            LocksInCommit locks;
            fails(operation, RPC_WALLET_ERROR);
            BOOST_CHECK_MESSAGE(Contains(operation->getErrorMessage(), "SendTransaction: "), operation->getErrorMessage());
        }
        BOOST_REQUIRE(Unlock());
        const auto operation = make();
        wallet->lockAt = LocksAtRead::TRANSPARENT;
        fails(operation, RPC_WALLET_UNLOCK_NEEDED);
    }
    // Between two post-quantum signatures
    for (const auto& make : {sendmanyPQ, mergePQ}) {
        BOOST_REQUIRE(Unlock());
        const auto operation = make();
        wallet->nSkip = 1;
        wallet->lockAt = LocksAtRead::PQ;
        fails(operation, RPC_WALLET_UNLOCK_NEEDED);
    }
    // At the top-up of an empty key pool, for the change key
    BOOST_REQUIRE(Unlock());
    {
        LOCK(pwalletMain->cs_wallet);
        pwalletMain->setKeyPool.clear();
    }
    const auto operation = sendmany();
    wallet->lockAt = LocksAtRead::NEW_KEY;
    fails(operation, RPC_WALLET_UNLOCK_NEEDED);

    for (const auto upgrade : {Consensus::UPGRADE_OVERWINTER, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_PQREADY})
        UpdateNetworkUpgradeParameters(upgrade, Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT);
}

/** z_mergetoaddress while the wallet locks at the read of a note's spending key, with real notes in the wallet. */
BOOST_AUTO_TEST_CASE(merge_call_whose_note_keys_cannot_be_read)
{
    hold.Release();
    BOOST_REQUIRE(WaitForWalletNotified(60000));
    {
        LOCK(cs_main);
        UpdateNetworkUpgradeParameters(Consensus::UPGRADE_OVERWINTER, chainActive.Height() + 1);
        UpdateNetworkUpgradeParameters(Consensus::UPGRADE_SAPLING, chainActive.Height() + 1);
    }
    BOOST_REQUIRE(Unlock());
    TransactionBuilder builder(Params().GetConsensus(), 102, pwalletMain);
    libzcash::SaplingPaymentAddress sapling;
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        sapling = pwalletMain->GenerateNewSaplingZKey();
    }
    builder.SetFee(0);
    builder.AddTransparentInput(COutPoint(uint256S("0x63"), 0), GetScriptForDestination(key), COIN);
    builder.AddSaplingOutput(uint256(), sapling, COIN);
    CWalletTx wtx(pwalletMain, builder.Build().GetTxOrThrow());
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        auto notes = pwalletMain->FindMySaplingNotes(wtx, 102).first;
        BOOST_REQUIRE_EQUAL(notes.size(), 1U);
        wtx.SetSaplingNoteData(notes);
    }
    const SaplingOutPoint note(AddConfirmed(wtx), 0);
    std::vector<std::pair<std::string, LocksAtRead::Read>> sources = {{"ANY_SAPLING", LocksAtRead::SAPLING}};
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        const libzcash::SproutPaymentAddress sprout = pwalletMain->GenerateNewSproutZKey();
        libzcash::SproutSpendingKey sk;
        BOOST_REQUIRE(pwalletMain->GetSproutSpendingKey(sprout, sk));
        CWalletTx received(pwalletMain, GetValidSproutReceive(sk, COIN, true));
        mapSproutNoteData_t notes = pwalletMain->FindMySproutNotes(received);
        BOOST_REQUIRE(!notes.empty());
        received.SetSproutNoteData(notes);
        AddConfirmed(received);
        sources.emplace_back("ANY_SPROUT", LocksAtRead::SPROUT);
    }
    for (const auto& source : sources) {
        BOOST_REQUIRE(Unlock());
        wallet->lockAt = source.second;
        BOOST_CHECK_EQUAL(ErrorCode([&] {
            tableRPC["z_mergetoaddress"]->actor(Arr({Arr({source.first}), taddr, Num("0")}), false);
        }), RPC_WALLET_UNLOCK_NEEDED);
        BOOST_CHECK(wallet->lockAt == LocksAtRead::NONE);
        BOOST_CHECK(pwalletMain->IsLocked());
    }
    {
        LOCK2(cs_main, pwalletMain->cs_wallet);
        BOOST_CHECK(!pwalletMain->IsLockedNote(note));
    }
    UpdateNetworkUpgradeParameters(Consensus::UPGRADE_OVERWINTER, Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT);
    UpdateNetworkUpgradeParameters(Consensus::UPGRADE_SAPLING, Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT);
}

BOOST_AUTO_TEST_SUITE_END()
