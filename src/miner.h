// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2013 The Bitcoin Core developers
// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

#ifndef BITCOIN_MINER_H
#define BITCOIN_MINER_H

#include "primitives/block.h"

#include <stdint.h>
#include <variant>

#include <boost/shared_ptr.hpp>

class CBlockIndex;
class CChainParams;
class CScript;
namespace Consensus { struct Params; };

static const bool DEFAULT_GENERATE = false;
static const int DEFAULT_GENERATE_THREADS = 1;

static const bool DEFAULT_PRINTPRIORITY = false;

class InvalidMinerAddress {
public:
    friend bool operator==(const InvalidMinerAddress &a, const InvalidMinerAddress &b) { return true; }
    friend bool operator<(const InvalidMinerAddress &a, const InvalidMinerAddress &b) { return true; }
};

typedef std::variant<InvalidMinerAddress, libzcash::SaplingPaymentAddress, boost::shared_ptr<CReserveScript>> MinerAddress;

class KeepMinerAddress
{
public:
    KeepMinerAddress() {}

    void operator()(const InvalidMinerAddress &invalid) const {}
    void operator()(const libzcash::SaplingPaymentAddress &pa) const {}
    void operator()(const boost::shared_ptr<CReserveScript> &coinbaseScript) const {
        coinbaseScript->KeepScript();
    }
};

bool IsShieldedMinerAddress(const MinerAddress& minerAddr);

/** The PQREADY coinbase rule as the node's own miner follows it (doc/pqready.md): why a block template at
 *  nHeight cannot pay `minerAddr`, or "" when it can. From step 2 (IsPQCoinbaseStep2Active) only a
 *  coinbase-eligible post-quantum script is paid; a post-quantum script is paid from the PQREADY upgrade
 *  (before step 1 its reward is shielded like any coinbase) and only where its scheme is active at nHeight
 *  and in use (IsPQCoinbaseSchemeUnusable). */
std::string PQCoinbaseMinerAddressRefusal(const MinerAddress& minerAddr, int nHeight, const Consensus::Params& consensus);

/** Resolve the mining address again (the AddressForMining signal) where a block at nHeight cannot pay `minerAddr`
 *  and no -mineraddress is set: a wallet node moves to its post-quantum mining address at step 2 without a
 *  restart. Called per template by the built-in miner, `generate` and a getblocktemplate long poll. Otherwise
 *  `minerAddr` is left as it is. */
void RefreshMinerAddress(MinerAddress& minerAddr, int nHeight, const Consensus::Params& consensus);

/** The wallet was locked, unlocked or encrypted (CCryptoKeyStore::NotifyStatusChanged; init connects the wallet). */
void NotifyMinerWalletStatusChanged();

/** What the built-in miner last resolved its address against: the tip and the wallet's lock state. */
struct MinerAddressRefreshGate {
    uint256 tip;
    uint64_t walletStatus = 0;
    bool resolved = false;
};

/** RefreshMinerAddress for the built-in miner's loop: the address is resolved again only when the tip or the
 *  wallet's lock state has changed since the last call. A template the PQREADY coinbase rule refuses (a locked
 *  wallet at step 2) is retried every second; without the gate each retry reserved and returned a keypool key.
 *  A wallet fixed live without a restart (a seed or key added) is resolved again only on the next tip or lock-state
 *  change, not at once: restart the node, as the refusal message says. */
void RefreshMinerAddress(MinerAddress& minerAddr, const CBlockIndex* tip, const Consensus::Params& consensus,
                         MinerAddressRefreshGate& gate);

class IsValidMinerAddress
{
public:
    IsValidMinerAddress() {}

    bool operator()(const InvalidMinerAddress &invalid) const {
        return false;
    }
    bool operator()(const libzcash::SaplingPaymentAddress &pa) const {
        return true;
    }
    bool operator()(const boost::shared_ptr<CReserveScript> &coinbaseScript) const {
        // Return false if no script was provided.  This can happen
        // due to some internal error but also if the keypool is empty.
        // In the latter case, already the pointer is NULL.
        return coinbaseScript.get() && !coinbaseScript->reserveScript.empty();
    }
};

struct CBlockTemplate
{
    CBlock block;
    std::vector<CAmount> vTxFees;
    std::vector<int64_t> vTxSigOps;
};

CMutableTransaction CreateCoinbaseTransaction(const CChainParams& chainparams, CAmount nFees, const MinerAddress& minerAddress, int nHeight);
/** The same coinbase with the scriptSig bytes after `<height> OP_0` given by the caller instead of read from the
 *  global COINBASE_FLAGS (which belongs to CreateNewBlock, under cs_main). The outputs, the development-fund
 *  rule (-ydf included) and the Sapling proof are those of the function above: it calls this one. Holds no lock
 *  and needs none, so getcoinbasetemplatefor proves outside cs_main. */
CMutableTransaction CreateCoinbaseTransaction(const CChainParams& chainparams, CAmount nFees, const MinerAddress& minerAddress, int nHeight, const CScript& coinbaseFlags);

/** Generate a new block, without valid proof-of-work */
CBlockTemplate* CreateNewBlock(const CChainParams& chainparams, const MinerAddress& minerAddress, const std::optional<CMutableTransaction>& next_coinbase_mtx = std::nullopt);

#ifdef ENABLE_MINING
/** Get -mineraddress */
void GetMinerAddress(MinerAddress &minerAddress);
/** Modify the extranonce in a block */
void IncrementExtraNonce(CBlock* pblock, const CBlockIndex* pindexPrev, unsigned int& nExtraNonce);
/** Run the miner threads */
void GenerateBitcoins(bool fGenerate, int nThreads, const CChainParams& chainparams);
#endif

void UpdateTime(CBlockHeader* pblock, const Consensus::Params& consensusParams, const CBlockIndex* pindexPrev);

#endif // BITCOIN_MINER_H
