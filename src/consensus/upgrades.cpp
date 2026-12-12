// Copyright (c) 2018 The Zcash developers
// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

#include "consensus/upgrades.h"

/**
 * General information about each network upgrade.
 * Ordered by Consensus::UpgradeIndex.
 */
const struct NUInfo NetworkUpgradeInfo[Consensus::MAX_NETWORK_UPGRADES] = {
    {
        .nBranchId = 0,
        .strName = "Sprout",
        .strInfo = "The Zcash network at launch",
    },
    {
        .nBranchId = 0x74736554,
        .strName = "Test dummy",
        .strInfo = "Test dummy info",
    },
    {
        .nBranchId = 0x5ba81b19,
        .strName = "Overwinter",
        .strInfo = "See https://z.cash/upgrade/overwinter/ for details.",
    },
    {
        .nBranchId = 0x76b809bb,
        .strName = "Sapling",
        .strInfo = "See https://z.cash/upgrade/sapling/ for details.",
    },
    {
        .nBranchId = 0x374d694f,
        .strName = "Ycash",
        .strInfo = "See https://y.cash for details.",
    },
    {
        .nBranchId = 0x8e471bd6,
        .strName = "Blossom",
        .strInfo = "See https://z.cash/upgrade/blossom.html for details.",
    },
    {
        .nBranchId = 0x66314da3,
        .strName = "Heartwood",
        .strInfo = "See https://z.cash/upgrade/heartwood/ for details.",
    },
    {
        .nBranchId = 0x19bd2d2f,
        .strName = "Canopy",
        .strInfo = "See https://z.cash/upgrade/canopy/ for details.",
    },
    {
        .nBranchId = 0xf919a198,
        .strName = "NU5",
        .strInfo = "See https://z.cash/upgrade/nu5/ for details.",
    },
    {
        // The testnet shadow fork (docs/plans/yellowback-testnet-shadow-fork-plan.md). This is
        // testnet-yb-slow's ID; testnet-legacy sets its own (LEGACY_SHADOW_BRANCH_ID) in its chain
        // parameters. Mainnet never activates it.
        .nBranchId = SLOW_SHADOW_BRANCH_ID,
        .strName = "Shadow",
        .strInfo = "Ycash testnet shadow fork of mainnet (testnet-yb-slow, testnet-legacy)",
    },
    {
        .nBranchId = PQREADY_BRANCH_ID,
        .strName = "PQReady",
        .strInfo = "Ycash post-quantum transparent signatures and addresses",
    },
    {
        .nBranchId = 0x6d5b7a31,
        .strName = "Vault",
        .strInfo = "Ycash vault primitive (docs/plans/yellowback-upgrade-plan.md)",
    },
    {
        .nBranchId = 0xffffffff,
        .strName = "ZFUTURE",
        .strInfo = "Future network upgrade (integration testing only)",
    }
};

const uint32_t SPROUT_BRANCH_ID = NetworkUpgradeInfo[Consensus::BASE_SPROUT].nBranchId;


/**
 * General information associating epoch with equihash parameters.
 * Ordered by Consensus::UpgradeIndex, to match NetworkUpgradeInfo.
 * TODO: Maybe refactor and include in NetworkUpgradeInfo
 * TODO: Make this const
 */
struct EquihashInfo EquihashUpgradeInfo[Consensus::MAX_NETWORK_UPGRADES] = {
    // BASE_SPROUT
    {
        /* N = */ EquihashInfo::DEFAULT_PARAMS,
        /* K = */ EquihashInfo::DEFAULT_PARAMS,
    },
    // UPGRADE_TESTDUMMY
    {
        /* N = */ EquihashInfo::DEFAULT_PARAMS,
        /* K = */ EquihashInfo::DEFAULT_PARAMS,
    },
    //  UPGRADE_OVERWINTER
    {
        /* N = */ EquihashInfo::DEFAULT_PARAMS,
        /* K = */ EquihashInfo::DEFAULT_PARAMS,
    },
    // UPGRADE SAPLING
    {
        /* N = */ EquihashInfo::DEFAULT_PARAMS,
        /* K = */ EquihashInfo::DEFAULT_PARAMS,
    },
    // UPGRADE YCASH
    {
        // The PoW change code is based on the work done by @bitcartel 
        // See: https://github.com/zcash/zcash/issues/1211#issuecomment-379882647
        /* N = */ 192,
        /* K = */   7,
    },
    // UPGRADE BLOSSOM
    {
        // The PoW change code is based on the work done by @bitcartel 
        // See: https://github.com/zcash/zcash/issues/1211#issuecomment-379882647
        /* N = */ 192,
        /* K = */   7,
    },
    // UPGRADE HEARTWOOD
    {
        // The PoW change code is based on the work done by @bitcartel 
        // See: https://github.com/zcash/zcash/issues/1211#issuecomment-379882647
        /* N = */ 192,
        /* K = */   7,
    },
    // UPGRADE CANOPY
    {
        // The PoW change code is based on the work done by @bitcartel 
        // See: https://github.com/zcash/zcash/issues/1211#issuecomment-379882647
        /* N = */ 192,
        /* K = */   7,
    },
    // UPGRADE NU5
    {
        // The PoW change code is based on the work done by @bitcartel 
        // See: https://github.com/zcash/zcash/issues/1211#issuecomment-379882647
        /* N = */ 192,
        /* K = */   7,
    },
    // UPGRADE SHADOW (testnet shadow fork: the same row as the epoch before it)
    {
        /* N = */ 192,
        /* K = */   7,
    },
    // UPGRADE PQREADY (the same row as the epoch before it, as Vault's)
    {
        /* N = */ 192,
        /* K = */   7,
    },
    // UPGRADE VAULT (the same row as the epoch before it, plan §15.1)
    {
        /* N = */ 192,
        /* K = */   7,
    },
    // UPGRADE ZFUTURE
    {
        // The PoW change code is based on the work done by @bitcartel 
        // See: https://github.com/zcash/zcash/issues/1211#issuecomment-379882647
        /* N = */ 192,
        /* K = */   7,
    }
};

UpgradeState NetworkUpgradeState(
    int nHeight,
    const Consensus::Params& params,
    Consensus::UpgradeIndex idx)
{
    assert(nHeight >= 0);
    assert(idx >= Consensus::BASE_SPROUT && idx < Consensus::MAX_NETWORK_UPGRADES);
    auto nActivationHeight = params.vUpgrades[idx].nActivationHeight;

    if (nActivationHeight == Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT) {
        return UPGRADE_DISABLED;
    } else if (nHeight >= nActivationHeight) {
        // From ZIP 200:
        //
        // ACTIVATION_HEIGHT
        //     The non-zero block height at which the network upgrade rules will come
        //     into effect, and be enforced as part of the blockchain consensus.
        //
        //     For removal of ambiguity, the block at height ACTIVATION_HEIGHT - 1 is
        //     subject to the pre-upgrade consensus rules, and would be the last common
        //     block in the event of a persistent pre-upgrade branch.
        return UPGRADE_ACTIVE;
    } else {
        return UPGRADE_PENDING;
    }
}

int CurrentEpoch(int nHeight, const Consensus::Params& params) {
    for (auto idxInt = Consensus::MAX_NETWORK_UPGRADES - 1; idxInt >= Consensus::BASE_SPROUT; idxInt--) {
        if (params.NetworkUpgradeActive(nHeight, Consensus::UpgradeIndex(idxInt))) {
            return idxInt;
        }
    }
    // Base case
    return Consensus::BASE_SPROUT;
}

uint32_t NetworkBranchId(Consensus::UpgradeIndex idx, const Consensus::Params& params) {
    assert(idx >= Consensus::BASE_SPROUT && idx < Consensus::MAX_NETWORK_UPGRADES);
    return params.vUpgrades[idx].nBranchId.value_or(NetworkUpgradeInfo[idx].nBranchId);
}

uint32_t CurrentEpochBranchId(int nHeight, const Consensus::Params& params) {
    return NetworkBranchId(Consensus::UpgradeIndex(CurrentEpoch(nHeight, params)), params);
}

uint32_t PrevEpochBranchId(uint32_t currentBranchId, const Consensus::Params& params) {
    for (int idx = Consensus::BASE_SPROUT + 1; idx < Consensus::MAX_NETWORK_UPGRADES; idx++) {
        if (currentBranchId == NetworkBranchId(Consensus::UpgradeIndex(idx), params)) {
            // Vault follows NU5, which Ycash never activates (NO_ACTIVATION_HEIGHT on every
            // network): its previous epoch is the highest upgrade below it that has an
            // activation height, so a signature under that epoch's branch ID is diagnosed as
            // "old-consensus-branch-id" (plan §15.1). The testnet shadow upgrade sits after
            // NU5 too, and Vault after it, so both walk back the same way. So does PQREADY,
            // between them. Where PQREADY shares Vault's height it names no epoch (CurrentEpoch
            // is Vault's from that block), so Vault's walk passes over it.
            if (idx == Consensus::UPGRADE_VAULT || idx == Consensus::UPGRADE_SHADOW || idx == Consensus::UPGRADE_PQREADY) {
                for (int prev = idx - 1; prev > Consensus::BASE_SPROUT; prev--) {
                    if (idx == Consensus::UPGRADE_VAULT && prev == Consensus::UPGRADE_PQREADY &&
                        params.vUpgrades[prev].nActivationHeight == params.vUpgrades[idx].nActivationHeight) {
                        continue;
                    }
                    if (params.vUpgrades[prev].nActivationHeight != Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT) {
                        return NetworkBranchId(Consensus::UpgradeIndex(prev), params);
                    }
                }
                return NetworkUpgradeInfo[Consensus::BASE_SPROUT].nBranchId;
            }
            return NetworkBranchId(Consensus::UpgradeIndex(idx - 1), params);
        }
    }
    // Base case
    return NetworkUpgradeInfo[Consensus::BASE_SPROUT].nBranchId;
}

bool IsConsensusBranchId(int branchId) {
    for (int idx = Consensus::BASE_SPROUT; idx < Consensus::MAX_NETWORK_UPGRADES; idx++) {
        if (branchId == NetworkUpgradeInfo[idx].nBranchId) {
            return true;
        }
    }
    return false;
}

bool IsConsensusBranchId(int branchId, const Consensus::Params& params) {
    for (int idx = Consensus::BASE_SPROUT; idx < Consensus::MAX_NETWORK_UPGRADES; idx++) {
        if (branchId == (int)NetworkBranchId(Consensus::UpgradeIndex(idx), params)) {
            return true;
        }
    }
    return false;
}

bool IsActivationHeight(
    int nHeight,
    const Consensus::Params& params,
    Consensus::UpgradeIndex idx)
{
    assert(idx >= Consensus::BASE_SPROUT && idx < Consensus::MAX_NETWORK_UPGRADES);

    // Don't count Sprout as an activation height
    if (idx == Consensus::BASE_SPROUT) {
        return false;
    }

    return nHeight >= 0 && nHeight == params.vUpgrades[idx].nActivationHeight;
}

bool IsActivationHeightForAnyUpgrade(
    int nHeight,
    const Consensus::Params& params)
{
    if (nHeight < 0) {
        return false;
    }

    // Don't count Sprout as an activation height
    for (int idx = Consensus::BASE_SPROUT + 1; idx < Consensus::MAX_NETWORK_UPGRADES; idx++) {
        if (nHeight == params.vUpgrades[idx].nActivationHeight)
            return true;
    }

    return false;
}

std::optional<int> NextEpoch(int nHeight, const Consensus::Params& params) {
    if (nHeight < 0) {
        return std::nullopt;
    }

    // Sprout is never pending
    for (auto idx = Consensus::BASE_SPROUT + 1; idx < Consensus::MAX_NETWORK_UPGRADES; idx++) {
        if (NetworkUpgradeState(nHeight, params, Consensus::UpgradeIndex(idx)) == UPGRADE_PENDING) {
            return idx;
        }
    }

    return std::nullopt;
}

std::optional<int> NextActivationHeight(
    int nHeight,
    const Consensus::Params& params)
{
    auto idx = NextEpoch(nHeight, params);
    if (idx) {
        return params.vUpgrades[idx.value()].nActivationHeight;
    }
    return std::nullopt;
}
