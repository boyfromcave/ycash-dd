// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2014 The Bitcoin Core developers
// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

#include "miner.h"
#ifdef ENABLE_MINING
#include "pow/tromp/equi_miner.h"
#endif

#include "amount.h"
#include "chainparams.h"
#include "consensus/consensus.h"
#include "consensus/funding.h"
#include "consensus/upgrades.h"
#include "consensus/validation.h"
#ifdef ENABLE_MINING
#include "crypto/equihash.h"
#endif
#include "hash.h"
#include "key_io.h"
#include "main.h"
#include "metrics.h"
#include "net.h"
#include "zcash/Note.hpp"
#include "policy/policy.h"
#include "policy/pqfeatures.h"
#include "pow.h"
#include "primitives/transaction.h"
#include "random.h"
#include "timedata.h"
#include "transaction_builder.h"
#include "ui_interface.h"
#include "util.h"
#include "utilmoneystr.h"
#include "validationinterface.h"
#include "yellowback/policy.h"
#include "vault/node.h"

#include <librustzcash.h>

#include <boost/thread.hpp>
#include <boost/tuple/tuple.hpp>
#include <atomic>
#ifdef ENABLE_MINING
#include <functional>
#endif
#include <mutex>

using namespace std;

//////////////////////////////////////////////////////////////////////////////
//
// BitcoinMiner
//

//
// Unconfirmed transactions in the memory pool often depend on other
// transactions in the memory pool. When we select transactions from the
// pool, we select by highest priority or fee rate, so we might consider
// transactions that depend on transactions that aren't yet in the block.
// The COrphan class keeps track of these 'temporary orphans' while
// CreateBlock is figuring out which transactions to include.
//
class COrphan
{
public:
    const CTransaction* ptx;
    set<uint256> setDependsOn;
    CFeeRate feeRate;
    double dPriority;

    COrphan(const CTransaction* ptxIn) : ptx(ptxIn), feeRate(0), dPriority(0)
    {
    }
};

uint64_t nLastBlockTx = 0;
uint64_t nLastBlockSize = 0;

// We want to sort transactions by priority and fee rate, so:
typedef boost::tuple<double, CFeeRate, const CTransaction*> TxPriority;
class TxPriorityCompare
{
    bool byFee;

public:
    TxPriorityCompare(bool _byFee) : byFee(_byFee) { }

    bool operator()(const TxPriority& a, const TxPriority& b)
    {
        if (byFee)
        {
            if (a.get<1>() == b.get<1>())
                return a.get<0>() < b.get<0>();
            return a.get<1>() < b.get<1>();
        }
        else
        {
            if (a.get<0>() == b.get<0>())
                return a.get<1>() < b.get<1>();
            return a.get<0>() < b.get<0>();
        }
    }
};

void UpdateTime(CBlockHeader* pblock, const Consensus::Params& consensusParams, const CBlockIndex* pindexPrev)
{
    auto medianTimePast = pindexPrev->GetMedianTimePast();
    auto nTime = std::max(medianTimePast + 1, GetTime());
    // See the comment in ContextualCheckBlockHeader() for background.
    if (consensusParams.FutureTimestampSoftForkActive(pindexPrev->nHeight + 1)) {
        nTime = std::min(nTime, medianTimePast + MAX_FUTURE_BLOCK_TIME_MTP);
    }
    pblock->nTime = nTime;

    // Updating time can change work required on testnet:
    if (consensusParams.nPowAllowMinDifficultyBlocksAfterHeight != std::nullopt) {
        pblock->nBits = GetNextWorkRequired(pindexPrev, pblock, consensusParams);
    }
}

bool IsShieldedMinerAddress(const MinerAddress& minerAddr) {
    return !(
        std::holds_alternative<InvalidMinerAddress>(minerAddr) ||
        std::holds_alternative<boost::shared_ptr<CReserveScript>>(minerAddr));
}

std::string PQCoinbaseMinerAddressRefusal(const MinerAddress& minerAddr, int nHeight, const Consensus::Params& consensus)
{
    const auto script = std::get_if<boost::shared_ptr<CReserveScript>>(&minerAddr);
    const bool pq = script && script->get() && IsPQCoinbaseScript(consensus, nHeight, (*script)->reserveScript);
    if (IsPQCoinbaseStep2Active(consensus, nHeight) && !pq) {
        // What to set, exactly. Without -mineraddress the wallet mines to a post-quantum address of its own from
        // step 2 (CWallet::GetAddressForMining), so that case is a wallet that could not make the key.
        // A locked wallet is the common case and needs no restart: unlocking it is named first (review N-1).
        const bool set = mapArgs.count("-mineraddress");
        return strprintf("from height %d a coinbase pays post-quantum addresses only (the post-quantum-only coinbase height, "
                         "step 2), and %s. %sMake a post-quantum address with `getnewaddress pq` (or take one of "
                         "another wallet), put mineraddress=<that address> in the configuration file (and "
                         "minetolocalwallet=0 if the address is not this wallet's) and restart the node",
                         consensus.nPQCoinbaseOnlyHeight,
                         set ? "-mineraddress is not a post-quantum address"
                             : "this node has no -mineraddress and its wallet could not make a post-quantum mining address (it is locked or has no seed)",
                         set ? "" : "If the wallet is locked, unlock it (`walletpassphrase`): mining resumes with no restart, and the "
                                    "address is kept when it is locked again. If it has no seed: ");
    }
    // A post-quantum address is paid from PQREADY (consensus has taken such a coinbase output since then;
    // before step 1 its reward is shielded like any coinbase), and only where its scheme is active at the
    // template's height: from step 1 consensus refuses the output (bad-cb-pq-scheme-inactive), and before it
    // the coin could not be spent until the scheme is admitted.
    if (pq && !consensus.NetworkUpgradeActive(nHeight, Consensus::UPGRADE_PQREADY)) {
        const int pqHeight = consensus.vUpgrades[Consensus::UPGRADE_PQREADY].nActivationHeight;
        if (pqHeight == Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT)
            return "the post-quantum -mineraddress cannot be used: this network has no PQREADY upgrade";
        return strprintf("the post-quantum -mineraddress is paid from height %d (the PQREADY upgrade); the next block is %d",
                         pqHeight, nHeight);
    }
    // A Bonsai script is not `pq`.
    if (script && script->get() && IsPQCoinbaseSchemeUnusable(consensus, nHeight, (*script)->reserveScript)) {
        return strprintf("the signature scheme of the post-quantum -mineraddress is not active at height %d, so its reward could "
                         "not be spent; use an address of an active scheme (`getnewaddress pqslh` makes an SLH-DSA-SHA2-128s one)",
                         nHeight);
    }
    return "";
}

void RefreshMinerAddress(MinerAddress& minerAddr, int nHeight, const Consensus::Params& consensus)
{
    // Only an address the node resolved itself is resolved again, and only when the one in hand cannot be paid
    // at nHeight: the wallet's reserve key is kept as it always was, block after block, until step 2 of the
    // PQREADY coinbase rule, where the wallet answers with its post-quantum mining address
    // (CWallet::GetAddressForMining). A -mineraddress is the operator's: CreateNewBlock refuses it by name.
    if (mapArgs.count("-mineraddress") || PQCoinbaseMinerAddressRefusal(minerAddr, nHeight, consensus).empty()) return;
    MinerAddress fresh;
    GetMainSignals().AddressForMining(fresh);
    if (std::visit(IsValidMinerAddress(), fresh)) minerAddr = fresh;
}

static std::atomic<uint64_t> g_minerWalletStatus{0};

void NotifyMinerWalletStatusChanged()
{
    ++g_minerWalletStatus;
}

void RefreshMinerAddress(MinerAddress& minerAddr, const CBlockIndex* tip, const Consensus::Params& consensus,
                         MinerAddressRefreshGate& gate)
{
    // Read before resolving: a lock or unlock during the call is seen on the next one.
    const uint64_t walletStatus = g_minerWalletStatus.load();
    if (gate.resolved && gate.tip == tip->GetBlockHash() && gate.walletStatus == walletStatus) return;
    gate.resolved = true;
    gate.tip = tip->GetBlockHash();
    gate.walletStatus = walletStatus;
    RefreshMinerAddress(minerAddr, tip->nHeight + 1, consensus);
}

class AddFundingStreamValueToTx
{
private:
    CMutableTransaction &mtx;
    void* ctx; 
    const CAmount fundingStreamValue;
    const libzcash::Zip212Enabled zip212Enabled;
public:
    AddFundingStreamValueToTx(
            CMutableTransaction &mtx, 
            void* ctx, 
            const CAmount fundingStreamValue,
            const libzcash::Zip212Enabled zip212Enabled): mtx(mtx), ctx(ctx), fundingStreamValue(fundingStreamValue), zip212Enabled(zip212Enabled) {}

    bool operator()(const libzcash::SaplingPaymentAddress& pa) const {
        uint256 ovk;
        auto note = libzcash::SaplingNote(pa, fundingStreamValue, zip212Enabled);
        auto output = OutputDescriptionInfo(ovk, note, NO_MEMO);

        auto odesc = output.Build(ctx);
        if (odesc) {
            mtx.vShieldedOutput.push_back(odesc.value());
            mtx.valueBalance -= fundingStreamValue;
            return true;
        } else {
            return false;
        }
    }

    bool operator()(const CScript& scriptPubKey) const {
        mtx.vout.push_back(CTxOut(fundingStreamValue, scriptPubKey));
        return true;
    }
};


class AddOutputsToCoinbaseTxAndSign
{
private:
    CMutableTransaction &mtx;
    const CChainParams &chainparams;
    const int nHeight;
    const CAmount nFees;

public:
    AddOutputsToCoinbaseTxAndSign(
        CMutableTransaction &mtx,
        const CChainParams &chainparams,
        const int nHeight,
        const CAmount nFees) : mtx(mtx), chainparams(chainparams), nHeight(nHeight), nFees(nFees) {}

    const libzcash::Zip212Enabled GetZip212Flag() const {
        if (chainparams.GetConsensus().NetworkUpgradeActive(nHeight, Consensus::UPGRADE_CANOPY)) {
            return libzcash::Zip212Enabled::AfterZip212;
        } else {
            return libzcash::Zip212Enabled::BeforeZip212;
        }
    }

    CAmount SetFoundersRewardAndGetMinerValue(void* ctx) const {
        auto block_subsidy = GetBlockSubsidy(nHeight, chainparams.GetConsensus());
        auto miner_reward = block_subsidy; // founders' reward or funding stream amounts will be subtracted below

        unsigned int nYdfFeePercentage = GetArg("-ydf", DEFAULT_YDF_FEE_PERCENTAGE);

        if (nHeight > 0) {
            if (!chainparams.GetConsensus().NetworkUpgradeActive(nHeight, Consensus::UPGRADE_YCASH)) {
                if (nHeight <= chainparams.GetConsensus().GetLastFoundersRewardBlockHeight(nHeight)) {
                    // Founders reward is 20% of the block subsidy
                    auto vFoundersReward = miner_reward / 5;
                    // Take some reward away from us
                    miner_reward -= vFoundersReward;
                    // And give it to the founders
                    mtx.vout.push_back(CTxOut(vFoundersReward, chainparams.GetFoundersRewardScriptAtHeight(nHeight)));
                }
            } else {
                CAmount vFoundersReward = 0;
                // check for YDF fee mandate height
                if (nHeight < chainparams.GetYdfMandateEndHeight()) {
                    // Founders reward is 5% of the block subsidy
                    vFoundersReward = miner_reward / 20;
                } else {
                    // Founders reward is optional
                    vFoundersReward = miner_reward * nYdfFeePercentage / 100;
                }
                // The PQREADY coinbase rule, step 2: a coinbase output that carries value pays a
                // post-quantum script, the fund's included (PQ-D12). The fund's script is not one, so
                // the voluntary output is left out from that height (init.cpp keeps the mandate below it).
                if (IsPQCoinbaseStep2Active(chainparams.GetConsensus(), nHeight) && !IsPQCoinbaseScript(chainparams.GetConsensus(), nHeight, chainparams.GetFoundersRewardScriptAtHeight(nHeight))) {
                    if (vFoundersReward > 0 && nHeight == chainparams.GetConsensus().nPQCoinbaseOnlyHeight)
                        LogPrintf("Mining: from height %d a coinbase pays post-quantum addresses only; the development-fund output (-ydf) is left out\n", nHeight);
                    vFoundersReward = 0;
                }

                // If miner sets ydf=0 in conf, coinbase tx created by his node has one output = full coinbase reward amount goes to miner
                if (vFoundersReward > 0) {
                    // Take some reward away from us
                    miner_reward -= vFoundersReward;
                    // And give it to the founders
                    mtx.vout.push_back(CTxOut(vFoundersReward, chainparams.GetFoundersRewardScriptAtHeight(nHeight)));
                }
            }

            // potential Funding Streams should also be deducted from remaining miner reward (as of Canopy activation)
            if (chainparams.GetConsensus().NetworkUpgradeActive(nHeight, Consensus::UPGRADE_CANOPY)) {
                auto fundingStreamElements = Consensus::GetActiveFundingStreamElements(
                    nHeight,
                    block_subsidy,
                    chainparams.GetConsensus());

                for (Consensus::FundingStreamElement fselem : fundingStreamElements) {
                    miner_reward -= fselem.second;
                    bool added = std::visit(AddFundingStreamValueToTx(mtx, ctx, fselem.second, GetZip212Flag()), fselem.first);
                    if (!added) {
                        librustzcash_sapling_proving_ctx_free(ctx);
                        throw new std::runtime_error("Failed to add funding stream output.");
                    }
                }
            }

        }

        return miner_reward + nFees;
    }

    void ComputeBindingSig(void* ctx) const {
        // Empty output script.
        uint256 dataToBeSigned;
        CScript scriptCode;
        try {
            dataToBeSigned = SignatureHash(
                scriptCode, mtx, NOT_AN_INPUT, SIGHASH_ALL, 0,
                CurrentEpochBranchId(nHeight, chainparams.GetConsensus()));
        } catch (std::logic_error ex) {
            librustzcash_sapling_proving_ctx_free(ctx);
            throw ex;
        }

        bool success = librustzcash_sapling_binding_sig(
            ctx,
            mtx.valueBalance,
            dataToBeSigned.begin(),
            mtx.bindingSig.data());

        if (!success) {
            librustzcash_sapling_proving_ctx_free(ctx);
            throw new std::runtime_error("An error occurred computing the binding signature.");
        }
    }

    void operator()(const InvalidMinerAddress &invalid) const {}

    // Create shielded output
    void operator()(const libzcash::SaplingPaymentAddress &pa) const {
        auto ctx = librustzcash_sapling_proving_ctx_init();

        auto miner_reward = SetFoundersRewardAndGetMinerValue(ctx);
        mtx.valueBalance -= miner_reward;

        uint256 ovk;

        auto note = libzcash::SaplingNote(pa, miner_reward, GetZip212Flag());
        auto output = OutputDescriptionInfo(ovk, note, NO_MEMO);

        auto odesc = output.Build(ctx);
        if (!odesc) {
            librustzcash_sapling_proving_ctx_free(ctx);
            throw new std::runtime_error("Failed to create shielded output for miner");
        }
        mtx.vShieldedOutput.push_back(odesc.value());

        ComputeBindingSig(ctx);

        librustzcash_sapling_proving_ctx_free(ctx);
    }

    // Create transparent output
    void operator()(const boost::shared_ptr<CReserveScript> &coinbaseScript) const {
        // Add the FR output and fetch the miner's output value.
        auto ctx = librustzcash_sapling_proving_ctx_init();

        // Miner output will be vout[0]; Founders' Reward & funding stream outputs
        // will follow.
        mtx.vout.resize(1);
        auto value = SetFoundersRewardAndGetMinerValue(ctx);

        // Now fill in the miner's output.
        mtx.vout[0] = CTxOut(value, coinbaseScript->reserveScript);

        if (mtx.vShieldedOutput.size() > 0) {
            ComputeBindingSig(ctx);
        }

        librustzcash_sapling_proving_ctx_free(ctx);
    }
};

CMutableTransaction CreateCoinbaseTransaction(const CChainParams& chainparams, CAmount nFees, const MinerAddress& minerAddress, int nHeight)
{
        return CreateCoinbaseTransaction(chainparams, nFees, minerAddress, nHeight, COINBASE_FLAGS);
}

CMutableTransaction CreateCoinbaseTransaction(const CChainParams& chainparams, CAmount nFees, const MinerAddress& minerAddress, int nHeight, const CScript& coinbaseFlags)
{
        CMutableTransaction mtx = CreateNewContextualCMutableTransaction(chainparams.GetConsensus(), nHeight);
        mtx.vin.resize(1);
        mtx.vin[0].prevout.SetNull();
        // Set to 0 so expiry height does not apply to coinbase txs
        mtx.nExpiryHeight = 0;

        // Add outputs and sign
        std::visit(
            AddOutputsToCoinbaseTxAndSign(mtx, chainparams, nHeight, nFees),
            minerAddress);

        mtx.vin[0].scriptSig = (CScript() << nHeight << OP_0) + coinbaseFlags;
        return mtx;
}

CBlockTemplate* CreateNewBlock(const CChainParams& chainparams, const MinerAddress& minerAddress, const std::optional<CMutableTransaction>& next_cb_mtx)
{
    // Create new block
    std::unique_ptr<CBlockTemplate> pblocktemplate(new CBlockTemplate());
    if(!pblocktemplate.get())
        return NULL;
    CBlock *pblock = &pblocktemplate->block; // pointer for convenience

    // -regtest only: allow overriding block.nVersion with
    // -blockversion=N to test forking scenarios
    if (chainparams.MineBlocksOnDemand())
        pblock->nVersion = GetArg("-blockversion", pblock->nVersion);

    // Add dummy coinbase tx as first transaction
    pblock->vtx.push_back(CTransaction());
    pblocktemplate->vTxFees.push_back(-1); // updated at end
    pblocktemplate->vTxSigOps.push_back(-1); // updated at end

    // Largest block you're willing to create:
    unsigned int nBlockMaxSize = GetArg("-blockmaxsize", DEFAULT_BLOCK_MAX_SIZE);
    // Limit to betweeen 1K and MAX_BLOCK_SIZE-1K for sanity:
    nBlockMaxSize = std::max((unsigned int)1000, std::min((unsigned int)(MAX_BLOCK_SIZE-1000), nBlockMaxSize));

    // How much of the block should be dedicated to high-priority transactions,
    // included regardless of the fees they pay
    unsigned int nBlockPrioritySize = GetArg("-blockprioritysize", DEFAULT_BLOCK_PRIORITY_SIZE);
    nBlockPrioritySize = std::min(nBlockMaxSize, nBlockPrioritySize);

    // Minimum block size you want to create; block will be filled with free transactions
    // until there are no more or the block reaches this size:
    unsigned int nBlockMinSize = GetArg("-blockminsize", DEFAULT_BLOCK_MIN_SIZE);
    nBlockMinSize = std::min(nBlockMaxSize, nBlockMinSize);

    // Collect memory pool transactions into the block
    CAmount nFees = 0;

    {
        LOCK2(cs_main, mempool.cs);
        // The PQREADY coinbase rule: no template that pays an address its coinbase may not pay at the next height.
        {
            const std::string refusal = PQCoinbaseMinerAddressRefusal(minerAddress, chainActive.Height() + 1, chainparams.GetConsensus());
            if (!refusal.empty()) throw std::runtime_error("pq-coinbase-miner-address: " + refusal);
        }
        COINBASE_FLAGS = yellowback::g_yellowback ? yellowback::policy::TagScript(*yellowback::g_yellowback) : CScript();
        std::optional<yellowback::TemplateView> ybview;
        if (yellowback::g_yellowback) ybview.emplace(yellowback::g_yellowback->TemplateView());
        CBlockIndex* pindexPrev = chainActive.Tip();
        const int nHeight = pindexPrev->nHeight + 1;
        uint32_t consensusBranchId = CurrentEpochBranchId(nHeight, chainparams.GetConsensus());
        pblock->nTime = GetTime();
        const int64_t nMedianTimePast = pindexPrev->GetMedianTimePast();
        CCoinsViewCache view(pcoinsTip);

        // UPGRADE_VAULT (plan §15.6 "Miner"): acts and the rate limit apply against a running
        // copy of the set state; a transaction that fails is skipped.
        std::unique_ptr<vault::VaultState> vaultRunning;
        if (chainparams.GetConsensus().NetworkUpgradeActive(nHeight, Consensus::UPGRADE_VAULT) && vault::g_vaultdb) {
            vaultRunning.reset(new vault::VaultState(*vault::g_vaultdb));
            vaultRunning->SetBlockHashes(vault::AncestorHashes(pindexPrev));
            vaultRunning->SetActivationHeight(chainparams.GetConsensus().vUpgrades[Consensus::UPGRADE_VAULT].nActivationHeight);
        }

        SaplingMerkleTree sapling_tree;
        assert(view.GetSaplingAnchorAt(view.GetBestAnchor(SAPLING), sapling_tree));

        // Priority order to process transactions
        list<COrphan> vOrphan; // list memory doesn't move
        map<uint256, vector<COrphan*> > mapDependers;
        bool fPrintPriority = GetBoolArg("-printpriority", DEFAULT_PRINTPRIORITY);

        // This vector will be sorted into a priority queue:
        vector<TxPriority> vecPriority;
        vecPriority.reserve(mempool.mapTx.size());

        // If we're given a coinbase tx, it's been precomputed, its fees are zero,
        // so we can't include any mempool transactions; this will be an empty block.
        if (!next_cb_mtx) {
            for (CTxMemPool::indexed_transaction_set::iterator mi = mempool.mapTx.begin();
                mi != mempool.mapTx.end(); ++mi)
            {
                const CTransaction& tx = mi->GetTx();

                int64_t nLockTimeCutoff = (STANDARD_LOCKTIME_VERIFY_FLAGS & LOCKTIME_MEDIAN_TIME_PAST)
                                        ? nMedianTimePast
                                        : pblock->GetBlockTime();

                if (tx.IsCoinBase() || !IsFinalTx(tx, nHeight, nLockTimeCutoff) || IsExpiredTx(tx, nHeight))
                    continue;

                // First use of the post-quantum features: after a reorganisation the mempool can hold what older peers refuse.
                if (PQFeatureRelayRefusal(tx, CCoinsViewMemPool(pcoinsTip, mempool), chainparams.GetConsensus(), nHeight))
                    continue;

                COrphan* porphan = NULL;
                double dPriority = 0;
                CAmount nTotalIn = 0;
                bool fMissingInputs = false;
                for (const CTxIn& txin : tx.vin)
                {
                    // Read prev transaction
                    if (!view.HaveCoins(txin.prevout.hash))
                    {
                        // This should never happen; all transactions in the memory
                        // pool should connect to either transactions in the chain
                        // or other transactions in the memory pool.
                        if (!mempool.mapTx.count(txin.prevout.hash))
                        {
                            LogPrintf("ERROR: mempool transaction missing input\n");
                            if (fDebug) assert("mempool transaction missing input" == 0);
                            fMissingInputs = true;
                            if (porphan)
                                vOrphan.pop_back();
                            break;
                        }

                        // Has to wait for dependencies
                        if (!porphan)
                        {
                            // Use list for automatic deletion
                            vOrphan.push_back(COrphan(&tx));
                            porphan = &vOrphan.back();
                        }
                        mapDependers[txin.prevout.hash].push_back(porphan);
                        porphan->setDependsOn.insert(txin.prevout.hash);
                        nTotalIn += mempool.mapTx.find(txin.prevout.hash)->GetTx().vout[txin.prevout.n].nValue;
                        continue;
                    }
                    const CCoins* coins = view.AccessCoins(txin.prevout.hash);
                    assert(coins);

                    CAmount nValueIn = coins->vout[txin.prevout.n].nValue;
                    nTotalIn += nValueIn;

                    int nConf = nHeight - coins->nHeight;

                    dPriority += (double)nValueIn * nConf;
                }
                nTotalIn += tx.GetShieldedValueIn();

                if (fMissingInputs) continue;

                // Priority is sum(valuein * age) / modified_txsize
                unsigned int nTxSize = ::GetSerializeSize(tx, SER_NETWORK, PROTOCOL_VERSION);
                dPriority = tx.ComputePriority(dPriority, nTxSize);

                uint256 hash = tx.GetHash();
                mempool.ApplyDeltas(hash, dPriority, nTotalIn);

                CFeeRate feeRate(nTotalIn-tx.GetValueOut(), nTxSize);

                if (porphan)
                {
                    porphan->dPriority = dPriority;
                    porphan->feeRate = feeRate;
                }
                else
                    vecPriority.push_back(TxPriority(dPriority, feeRate, &(mi->GetTx())));
            }
        }

        // Collect transactions into block
        uint64_t nBlockSize = 1000;
        uint64_t nBlockTx = 0;
        int nBlockSigOps = 100;
        bool fSortedByFee = (nBlockPrioritySize <= 0);

        TxPriorityCompare comparer(fSortedByFee);
        std::make_heap(vecPriority.begin(), vecPriority.end(), comparer);

        // We want to track the value pool, but if the miner gets
        // invoked on an old block before the hardcoded fallback
        // is active we don't want to trip up any assertions. So,
        // we only adhere to the turnstile (as a miner) if we
        // actually have all of the information necessary to do
        // so.
        CAmount sproutValue = 0;
        CAmount saplingValue = 0;
        bool monitoring_pool_balances = true;
        if (chainparams.ZIP209Enabled()) {
            if (pindexPrev->nChainSproutValue) {
                sproutValue = *pindexPrev->nChainSproutValue;
            } else {
                monitoring_pool_balances = false;
            }
            if (pindexPrev->nChainSaplingValue) {
                saplingValue = *pindexPrev->nChainSaplingValue;
            } else {
                monitoring_pool_balances = false;
            }
        }

        while (!vecPriority.empty())
        {
            // Take highest priority transaction off the priority queue:
            double dPriority = vecPriority.front().get<0>();
            CFeeRate feeRate = vecPriority.front().get<1>();
            const CTransaction& tx = *(vecPriority.front().get<2>());

            std::pop_heap(vecPriority.begin(), vecPriority.end(), comparer);
            vecPriority.pop_back();

            // Size limits
            unsigned int nTxSize = ::GetSerializeSize(tx, SER_NETWORK, PROTOCOL_VERSION);
            if (nBlockSize + nTxSize >= nBlockMaxSize)
                continue;

            // Legacy limits on sigOps:
            unsigned int nTxSigOps = GetLegacySigOpCount(tx);
            if (nBlockSigOps + nTxSigOps >= MAX_BLOCK_SIGOPS)
                continue;

            // Skip free transactions if we're past the minimum block size:
            const uint256& hash = tx.GetHash();
            double dPriorityDelta = 0;
            CAmount nFeeDelta = 0;
            mempool.ApplyDeltas(hash, dPriorityDelta, nFeeDelta);
            if (fSortedByFee && (dPriorityDelta <= 0) && (nFeeDelta <= 0) && (feeRate < ::minRelayTxFee) && (nBlockSize + nTxSize >= nBlockMinSize))
                continue;

            // Prioritise by fee once past the priority size or we run out of high-priority
            // transactions:
            if (!fSortedByFee &&
                ((nBlockSize + nTxSize >= nBlockPrioritySize) || !AllowFree(dPriority)))
            {
                fSortedByFee = true;
                comparer = TxPriorityCompare(fSortedByFee);
                std::make_heap(vecPriority.begin(), vecPriority.end(), comparer);
            }

            if (!view.HaveInputs(tx))
                continue;

            // BIP68 relative lock-times at nHeight (UPGRADE_VAULT, plan §15.2).
            if (chainparams.GetConsensus().NetworkUpgradeActive(nHeight, Consensus::UPGRADE_VAULT)) {
                CValidationState lockState;
                if (!ContextualCheckSequenceLocks(tx, view, nHeight, lockState, false))
                    continue;
            }

            CAmount nTxFees = view.GetValueIn(tx)-tx.GetValueOut();

            nTxSigOps += GetP2SHSigOpCount(tx, view);
            nTxSigOps += GetPQSigOpCount(tx, view); // policy: 20 per OP_CHECKPQSIG (quantum plan D-Q-7)
            if (nBlockSigOps + nTxSigOps >= MAX_BLOCK_SIGOPS)
                continue;

            // Note that flags: we don't want to set mempool/IsStandard()
            // policy here, but we still have to ensure that the block we
            // create only contains transactions that are valid in new blocks.
            CValidationState state;
            // The coin of every input (HaveInputs above), for shared post-quantum signatures.
            std::vector<CTxOut> spentCoins;
            for (const CTxIn& txin : tx.vin) spentCoins.push_back(view.GetOutputFor(txin));
            PrecomputedTransactionData txdata(tx, spentCoins);
            // UPGRADE_VAULT adds CSV and the set opcodes at nHeight (plan §15.1).
            if (!ContextualCheckInputs(tx, state, view, true, MANDATORY_SCRIPT_VERIFY_FLAGS | GetVaultScriptFlags(nHeight, chainparams.GetConsensus()), true, txdata, chainparams.GetConsensus(), consensusBranchId))
                continue;

            // UPGRADE_VAULT: a trial against the running set state, committed below once nothing else can refuse the tx
            std::optional<vault::VaultState> vaultTrial;
            if (vaultRunning) {
                vaultTrial.emplace(*vaultRunning);
                vault::ViewCoinAccessor vaultCoins(view, nHeight);
                if (auto vaultBad = vaultTrial->ApplyTx(tx, nHeight, vaultCoins)) {
                    LogPrint("vault", "CreateNewBlock(): skipping %s: %s\n", tx.GetHash().ToString(), vaultBad->c_str());
                    continue;
                }
            }

            // The YED module (upgrade plan U-21), after the primitive's trial: a kept candidate's effect joins the
            // template overlay, so nothing but the turnstile may refuse it afterwards.
            if (ybview && !yellowback::policy::FilterTemplate(*ybview, tx, nHeight)) continue;

            if (chainparams.ZIP209Enabled() && monitoring_pool_balances) {
                // Does this transaction lead to a turnstile violation?

                CAmount sproutValueDummy = sproutValue;
                CAmount saplingValueDummy = saplingValue;

                saplingValueDummy += -tx.valueBalance;

                for (auto js : tx.vJoinSplit) {
                    sproutValueDummy += js.vpub_old;
                    sproutValueDummy -= js.vpub_new;
                }

                if (sproutValueDummy < 0) {
                    LogPrintf("CreateNewBlock(): tx %s appears to violate Sprout turnstile\n", tx.GetHash().ToString());
                    continue;
                }
                if (saplingValueDummy < 0) {
                    LogPrintf("CreateNewBlock(): tx %s appears to violate Sapling turnstile\n", tx.GetHash().ToString());
                    continue;
                }

                sproutValue = sproutValueDummy;
                saplingValue = saplingValueDummy;
            }

            if (vaultTrial) {
                for (const auto& change : vaultTrial->Changes()) {
                    if (change.second) vaultRunning->Put(change.first, *change.second);
                    else vaultRunning->Erase(change.first);
                }
            }
            UpdateCoins(tx, view, nHeight);

            // Added
            pblock->vtx.push_back(tx);
            pblocktemplate->vTxFees.push_back(nTxFees);
            pblocktemplate->vTxSigOps.push_back(nTxSigOps);
            nBlockSize += nTxSize;
            ++nBlockTx;
            nBlockSigOps += nTxSigOps;
            nFees += nTxFees;

            if (fPrintPriority)
            {
                LogPrintf("priority %.1f fee %s txid %s\n",
                    dPriority, feeRate.ToString(), tx.GetHash().ToString());
            }

            // Add transactions that depend on this one to the priority queue
            if (mapDependers.count(hash))
            {
                for (COrphan* porphan : mapDependers[hash])
                {
                    if (!porphan->setDependsOn.empty())
                    {
                        porphan->setDependsOn.erase(hash);
                        if (porphan->setDependsOn.empty())
                        {
                            vecPriority.push_back(TxPriority(porphan->dPriority, porphan->feeRate, porphan->ptx));
                            std::push_heap(vecPriority.begin(), vecPriority.end(), comparer);
                        }
                    }
                }
            }
        }

        nLastBlockTx = nBlockTx;
        nLastBlockSize = nBlockSize;
        LogPrintf("CreateNewBlock(): total size %u\n", nBlockSize);

        // Create coinbase tx
        if (next_cb_mtx) {
            pblock->vtx[0] = *next_cb_mtx;
        } else {
            pblock->vtx[0] = CreateCoinbaseTransaction(chainparams, nFees, minerAddress, nHeight);
        }
        pblocktemplate->vTxFees[0] = -nFees;

        // Update the Sapling commitment tree.
        for (const CTransaction& tx : pblock->vtx) {
            for (const OutputDescription& odesc : tx.vShieldedOutput) {
                sapling_tree.append(odesc.cmu);
            }
        }

        // Randomise nonce
        arith_uint256 nonce = UintToArith256(GetRandHash());
        // Clear the top and bottom 16 bits (for local use as thread flags and counters)
        nonce <<= 32;
        nonce >>= 16;
        pblock->nNonce = ArithToUint256(nonce);

        uint32_t prevConsensusBranchId = CurrentEpochBranchId(pindexPrev->nHeight, chainparams.GetConsensus());

        // Fill in header
        pblock->hashPrevBlock  = pindexPrev->GetBlockHash();
        if (IsActivationHeight(nHeight, chainparams.GetConsensus(), Consensus::UPGRADE_HEARTWOOD)) {
            pblock->hashLightClientRoot.SetNull();
        } else if (chainparams.GetConsensus().NetworkUpgradeActive(nHeight, Consensus::UPGRADE_HEARTWOOD)) {
            pblock->hashLightClientRoot = view.GetHistoryRoot(prevConsensusBranchId);
        } else {
            pblock->hashLightClientRoot = sapling_tree.root();
        }
        UpdateTime(pblock, chainparams.GetConsensus(), pindexPrev);
        pblock->nBits          = GetNextWorkRequired(pindexPrev, pblock, chainparams.GetConsensus());
        pblock->nSolution.clear();
        pblocktemplate->vTxSigOps[0] = GetLegacySigOpCount(pblock->vtx[0]);

        CValidationState state;
        if (!TestBlockValidity(state, chainparams, *pblock, pindexPrev, false))
            throw std::runtime_error(std::string("CreateNewBlock(): TestBlockValidity failed: ") + state.GetRejectReason());
    }

    return pblocktemplate.release();
}

//////////////////////////////////////////////////////////////////////////////
//
// Internal miner
//

#ifdef ENABLE_MINING

class MinerAddressScript : public CReserveScript
{
    // CReserveScript requires implementing this function, so that if an
    // internal (not-visible) wallet address is used, the wallet can mark it as
    // important when a block is mined (so it then appears to the user).
    // If -mineraddress is set, the user already knows about and is managing the
    // address, so we don't need to do anything here.
    void KeepScript() {}
};

void GetMinerAddress(MinerAddress &minerAddress)
{
    KeyIO keyIO(Params());

    // Try a transparent address first
    auto mAddrArg = GetArg("-mineraddress", "");
    CTxDestination addr = keyIO.DecodeDestination(mAddrArg);
    if (const CKeyID* keyID = std::get_if<CKeyID>(&addr)) {   // P2PKH only: init refuses P2SH and PQ (sq…) addresses
        boost::shared_ptr<MinerAddressScript> mAddr(new MinerAddressScript());

        mAddr->reserveScript = CScript() << OP_DUP << OP_HASH160 << ToByteVector(*keyID) << OP_EQUALVERIFY << OP_CHECKSIG;
        minerAddress = mAddr;
    } else if (IsPQKeyDestination(addr)) {
        // A post-quantum address (the PQREADY coinbase rule): the miner pays its script. Whether a template
        // may pay it at its height is CreateNewBlock's check (PQCoinbaseMinerAddressRefusal).
        boost::shared_ptr<MinerAddressScript> mAddr(new MinerAddressScript());
        mAddr->reserveScript = GetScriptForDestination(addr);
        minerAddress = mAddr;
    } else {
        // Try a Sapling address
        auto zaddr = keyIO.DecodePaymentAddress(mAddrArg);
        if (IsValidPaymentAddress(zaddr)) {
            if (std::get_if<libzcash::SaplingPaymentAddress>(&zaddr) != nullptr) {
                minerAddress = std::get<libzcash::SaplingPaymentAddress>(zaddr);
            }
        }
    }
}

void IncrementExtraNonce(CBlock* pblock, const CBlockIndex* pindexPrev, unsigned int& nExtraNonce)
{
    // Update nExtraNonce
    static uint256 hashPrevBlock;
    if (hashPrevBlock != pblock->hashPrevBlock)
    {
        nExtraNonce = 0;
        hashPrevBlock = pblock->hashPrevBlock;
    }
    ++nExtraNonce;
    unsigned int nHeight = pindexPrev->nHeight+1; // Height first in coinbase required for block.version=2
    CMutableTransaction txCoinbase(pblock->vtx[0]);
    txCoinbase.vin[0].scriptSig = (CScript() << nHeight << CScriptNum(nExtraNonce)) + COINBASE_FLAGS;
    assert(txCoinbase.vin[0].scriptSig.size() <= 100);

    pblock->vtx[0] = txCoinbase;
    pblock->hashMerkleRoot = pblock->BuildMerkleTree();
}

static bool ProcessBlockFound(const CBlock* pblock, const CChainParams& chainparams)
{
    LogPrintf("%s\n", pblock->ToString());
    LogPrintf("generated %s\n", FormatMoney(pblock->vtx[0].vout[0].nValue));

    // Found a solution
    {
        LOCK(cs_main);
        if (pblock->hashPrevBlock != chainActive.Tip()->GetBlockHash())
            return error("ZcashMiner: generated block is stale");
    }

    // Process this block the same as if we had received it from another node
    CValidationState state;
    if (!ProcessNewBlock(state, chainparams, NULL, pblock, true, NULL))
        return error("ZcashMiner: ProcessNewBlock, block not accepted");

    TrackMinedBlock(pblock->GetHash());

    return true;
}

void static BitcoinMiner(const CChainParams& chainparams)
{
    LogPrintf("ZcashMiner started\n");
    SetThreadPriority(THREAD_PRIORITY_LOWEST);
    RenameThread("zcash-miner");

    // Each thread has its own counter
    unsigned int nExtraNonce = 0;

    MinerAddress minerAddress;
    GetMainSignals().AddressForMining(minerAddress);

    unsigned int n = chainparams.GetConsensus().nEquihashN;
    unsigned int k = chainparams.GetConsensus().nEquihashK;

    std::string solver = GetArg("-equihashsolver", "default");
    assert(solver == "tromp" || solver == "default");
    

    std::mutex m_cs;
    bool cancelSolver = false;
    boost::signals2::connection c = uiInterface.NotifyBlockTip.connect(
        [&m_cs, &cancelSolver](bool, const CBlockIndex *) mutable {
            std::lock_guard<std::mutex> lock{m_cs};
            cancelSolver = true;
        }
    );
    miningTimer.start();

    try {
        // Throw an error if no address valid for mining was provided.
        if (!std::visit(IsValidMinerAddress(), minerAddress)) {
            throw std::runtime_error("No miner address available (mining requires a wallet or -mineraddress)");
        }
        std::string lastRefusal;   // the PQREADY coinbase rule's refusal of the address, while it lasts
        MinerAddressRefreshGate refreshGate;   // the tip and lock state the address was last resolved against

        while (true) {
            if (chainparams.MiningRequiresPeers()) {
                // Busy-wait for the network to come online so we don't waste time mining
                // on an obsolete chain. In regtest mode we expect to fly solo.
                miningTimer.stop();
                do {
                    bool fvNodesEmpty;
                    {
                        LOCK(cs_vNodes);
                        fvNodesEmpty = vNodes.empty();
                    }
                    if (!fvNodesEmpty && !IsInitialBlockDownload(chainparams.GetConsensus()))
                        break;
                    MilliSleep(1000);
                } while (true);
                miningTimer.start();
            }

            //
            // Create new block
            //
            unsigned int nTransactionsUpdatedLast = mempool.GetTransactionsUpdated();
           
            // Get the height of current tip
            int nHeight = chainActive.Height();
            if (nHeight == -1) {
                LogPrintf("Error in YcashMiner: chainActive.Height() returned -1\n");
                return;
            }
            CBlockIndex* pindexPrev = chainActive[nHeight];

            // Get equihash parameters for the next block to be mined.
            unsigned int n = chainparams.EquihashN(nHeight + 1);
            unsigned int k = chainparams.EquihashK(nHeight + 1);
            LogPrint("pow", "Using Equihash solver \"%s\" with n = %u, k = %u\n", solver, n, k);

            // The mining address is resolved again where the next block cannot pay the one in hand
            // (RefreshMinerAddress), under cs_main so that the template is built on the tip it was resolved for,
            // and only when the tip or the wallet's lock state has changed since it was last resolved.
            unique_ptr<CBlockTemplate> pblocktemplate;
            try {
                LOCK(cs_main);
                RefreshMinerAddress(minerAddress, chainActive.Tip(), chainparams.GetConsensus(), refreshGate);
                pblocktemplate.reset(CreateNewBlock(chainparams, minerAddress));
            } catch (const std::runtime_error& e) {
                // The PQREADY coinbase rule refuses this address at the next height (a wallet that is locked
                // at step 2, a post-quantum -mineraddress below PQREADY or its scheme's height): the thread
                // waits and tries again, so unlocking the wallet or reaching the height resumes mining with
                // no restart. Logged once per change of the refusal. Any other error ends the thread as before.
                const std::string what = e.what();
                if (what.rfind("pq-coinbase-miner-address: ", 0) != 0) throw;
                if (what != lastRefusal) {
                    LogPrintf("ZcashMiner: waiting: %s\n", what);
                    lastRefusal = what;
                }
                MilliSleep(1000);
                continue;
            }
            if (!lastRefusal.empty()) {
                LogPrintf("ZcashMiner: the mining address is accepted again; mining resumes\n");
                lastRefusal.clear();
            }
            if (!pblocktemplate.get())
            {
                if (GetArg("-mineraddress", "").empty()) {
                    LogPrintf("Error in ZcashMiner: Keypool ran out, please call keypoolrefill before restarting the mining thread\n");
                } else {
                    // Should never reach here, because -mineraddress validity is checked in init.cpp
                    LogPrintf("Error in ZcashMiner: Invalid -mineraddress\n");
                }
                return;
            }
            CBlock *pblock = &pblocktemplate->block;
            {
                LOCK(cs_main);
                IncrementExtraNonce(pblock, pindexPrev, nExtraNonce);
            }

            LogPrintf("Running ZcashMiner with %u transactions in block (%u bytes)\n", pblock->vtx.size(),
                ::GetSerializeSize(*pblock, SER_NETWORK, PROTOCOL_VERSION));

            //
            // Search
            //
            int64_t nStart = GetTime();
            arith_uint256 hashTarget = arith_uint256().SetCompact(pblock->nBits);

            while (true) {
                // Hash state
                eh_HashState state;
                EhInitialiseState(n, k, state);

                // I = the block header minus nonce and solution.
                CEquihashInput I{*pblock};
                CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
                ss << I;

                // H(I||...
                state.Update((unsigned char*)&ss[0], ss.size());

                // H(I||V||...
                eh_HashState curr_state;
                curr_state = state;
                curr_state.Update(pblock->nNonce.begin(), pblock->nNonce.size());

                // (x_1, x_2, ...) = A(I, V, n, k)
                LogPrint("pow", "Running Equihash solver \"%s\" with nNonce = %s\n",
                         solver, pblock->nNonce.ToString());

                std::function<bool(std::vector<unsigned char>)> validBlock =
                        [&pblock, &hashTarget, &chainparams, &m_cs, &cancelSolver, &minerAddress]
                        (std::vector<unsigned char> soln) {
                    // Write the solution to the hash and compute the result.
                    LogPrint("pow", "- Checking solution against target\n");
                    pblock->nSolution = soln;
                    solutionTargetChecks.increment();

                    if (UintToArith256(pblock->GetHash()) > hashTarget) {
                        return false;
                    }

                    // Found a solution
                    SetThreadPriority(THREAD_PRIORITY_NORMAL);
                    LogPrintf("ZcashMiner:\n");
                    LogPrintf("proof-of-work found  \n  hash: %s  \ntarget: %s\n", pblock->GetHash().GetHex(), hashTarget.GetHex());
                    if (ProcessBlockFound(pblock, chainparams)) {
                        // Ignore chain updates caused by us
                        std::lock_guard<std::mutex> lock{m_cs};
                        cancelSolver = false;
                    }
                    SetThreadPriority(THREAD_PRIORITY_LOWEST);
                    std::visit(KeepMinerAddress(), minerAddress);

                    // In regression test mode, stop mining after a block is found.
                    if (chainparams.MineBlocksOnDemand()) {
                        // Increment here because throwing skips the call below
                        ehSolverRuns.increment();
                        throw boost::thread_interrupted();
                    }

                    return true;
                };
                std::function<bool(EhSolverCancelCheck)> cancelled = [&m_cs, &cancelSolver](EhSolverCancelCheck pos) {
                    std::lock_guard<std::mutex> lock{m_cs};
                    return cancelSolver;
                };

                // TODO: factor this out into a function with the same API for each solver.
                if (solver == "tromp") {
                    // Create solver and initialize it.
                    equi eq(1);
                    eq.setstate(curr_state.inner.get());

                    // Initialization done, start algo driver.
                    eq.digit0(0);
                    eq.xfull = eq.bfull = eq.hfull = 0;
                    eq.showbsizes(0);
                    for (u32 r = 1; r < WK; r++) {
                        (r&1) ? eq.digitodd(r, 0) : eq.digiteven(r, 0);
                        eq.xfull = eq.bfull = eq.hfull = 0;
                        eq.showbsizes(r);
                    }
                    eq.digitK(0);
                    ehSolverRuns.increment();

                    // Convert solution indices to byte array (decompress) and pass it to validBlock method.
                    for (size_t s = 0; s < eq.nsols; s++) {
                        LogPrint("pow", "Checking solution %d\n", s+1);
                        std::vector<eh_index> index_vector(PROOFSIZE);
                        for (size_t i = 0; i < PROOFSIZE; i++) {
                            index_vector[i] = eq.sols[s][i];
                        }
                        std::vector<unsigned char> sol_char = GetMinimalFromIndices(index_vector, DIGITBITS);

                        if (validBlock(sol_char)) {
                            // If we find a POW solution, do not try other solutions
                            // because they become invalid as we created a new block in blockchain.
                            break;
                        }
                    }
                } else {
                    try {
                        // If we find a valid block, we rebuild
                        bool found = EhOptimisedSolve(n, k, curr_state, validBlock, cancelled);
                        ehSolverRuns.increment();
                        if (found) {
                            break;
                        }
                    } catch (EhSolverCancelledException&) {
                        LogPrint("pow", "Equihash solver cancelled\n");
                        std::lock_guard<std::mutex> lock{m_cs};
                        cancelSolver = false;
                    }
                }

                // Check for stop or if block needs to be rebuilt
                boost::this_thread::interruption_point();
                // Regtest mode doesn't require peers
                if (vNodes.empty() && chainparams.MiningRequiresPeers())
                    break;
                if ((UintToArith256(pblock->nNonce) & 0xffff) == 0xffff)
                    break;
                if (mempool.GetTransactionsUpdated() != nTransactionsUpdatedLast && GetTime() - nStart > 60)
                    break;
                if (pindexPrev != chainActive.Tip())
                    break;

                // Update nNonce and nTime
                pblock->nNonce = ArithToUint256(UintToArith256(pblock->nNonce) + 1);
                UpdateTime(pblock, chainparams.GetConsensus(), pindexPrev);
                if (chainparams.GetConsensus().nPowAllowMinDifficultyBlocksAfterHeight != std::nullopt ||
                    chainparams.GetConsensus().scaledDifficultyAtYcashFork)
                {
                    // Changing pblock->nTime can change work required on testnet or ycash mainnet fork block:
                    hashTarget.SetCompact(pblock->nBits);
                }
            }
        }
    }
    catch (const boost::thread_interrupted&)
    {
        miningTimer.stop();
        c.disconnect();
        LogPrintf("ZcashMiner terminated\n");
        throw;
    }
    catch (const std::runtime_error &e)
    {
        miningTimer.stop();
        c.disconnect();
        LogPrintf("ZcashMiner runtime error: %s\n", e.what());
        return;
    }
    miningTimer.stop();
    c.disconnect();
}

void GenerateBitcoins(bool fGenerate, int nThreads, const CChainParams& chainparams)
{
    static boost::thread_group* minerThreads = NULL;

    if (nThreads < 0)
        nThreads = GetNumCores();

    if (minerThreads != NULL)
    {
        minerThreads->interrupt_all();
        minerThreads->join_all();
        delete minerThreads;
        minerThreads = NULL;
    }

    if (nThreads == 0 || !fGenerate)
        return;

    minerThreads = new boost::thread_group();
    for (int i = 0; i < nThreads; i++) {
        minerThreads->create_thread(boost::bind(&BitcoinMiner, boost::cref(chainparams)));
    }
}

#endif // ENABLE_MINING
