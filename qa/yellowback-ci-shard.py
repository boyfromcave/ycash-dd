#!/usr/bin/env python3
# Copyright (c) 2026 The Ycash developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://www.opensource.org/licenses/mit-license.php .

"""
Split the push tier's functional scripts across the CI matrix of .github/workflows/yellowback-tests.yml.

    qa/yellowback-ci-shard.py --shard K --of N NAME...   print the names of shard K (1-based) of N
    qa/yellowback-ci-shard.py --plan N NAME...           print every shard of N with its estimated time
    qa/yellowback-ci-shard.py --check NAME...            fail unless, for every N in 1..8, the shards
                                                         partition NAME... (each name in exactly one
                                                         shard, none empty while names remain); warns
                                                         about names without a measured weight

Longest-processing-time first: names sorted by weight (descending, then by name), each given to the
least-loaded shard (lowest index on a tie). Deterministic, so every matrix job computes the same split
from the same list without talking to the others. A name the table does not know weighs DEFAULT; it
still runs, in some shard, and --check says so (re-measure and add it).

Standard library only (CI runs it with the runner's python3).
"""

import argparse
import sys

# Seconds per script. "m" rows were measured one script at a time on 2026-10-06 (integration tree
# a903fae2f, three scripts in parallel on a laptop at load 20-36, so absolute values run high); the
# rest are estimates from the scripts' size and the old single job's 36 min at -j4. Only the ratios
# matter: rpc-tests.py runs each shard's scripts -j4. Re-measure from a CI run's per-script durations
# (rpc-tests.py prints them) and replace the estimates.
WEIGHTS = {
    "yellowback_index": 440,            # m
    "yellowback_claim": 325,            # m
    "yellowback_interm": 160,           # m (2026-10-08, in-term line: 208 s beside yellowback_index at 587 s, scaled to its 440)
    "yellowback_mining": 290,           # m
    "yellowback_lifecycle": 265,        # m
    "yellowback_void_mint": 260,        # m
    "yellowback_wallet_restore": 250,   # m
    "yellowback_mint_armed": 120,       # m
    "yellowback_upgrade": 75,           # m
    "yellowback_activation_reorg": 300,  # estimate (2026-10-28): two activations' price windows
    "yellowback_reorg_restart": 300,     # estimate: five restarts, one -reindex-yellowback
    "yellowback_redeem_boundary": 200,   # estimate
    "yellowback_hardening": 400,
    "yellowback_enforcement": 400,      # harden line only (retired by the upgrade)
    "yellowback_attest_enforcement": 300,  # harden line only
    "yellowback_activation": 250,       # harden line only
    "vault_primitive": 400,
    "yellowback_attest": 350,
    "yellowback_attest_wallet": 300,
    "yellowback_sapling": 300,
    "yellowback_wallet_lifecycle": 300,
    "vault_rpc": 250,
    "vault_rpc_contract": 120,
    "yellowback_stock_node": 200,
    "yellowback_stratum": 200,
    "yellowback_chainviz": 200,
    "vault_slashing": 200,
    "vault_bridge": 200,
    "wallet_address_matrix": 300,       # estimate (2026-11-10): 20 sends, five SLH-DSA spends, a reorg, three merges
    "wallet_pq_fee_cap": 60,            # measured 2026-11-11: two restarts, a merge, a capped send
    "wallet_pq_sendmany_lock": 45,      # measured 2026-11-16: one 24-input SLH-DSA send, a merge refused while it signs
    "wallet_yed_ecc_token": 90,         # measured 2026-11-11: Yellowback live late, a mint and a transfer
    "wallet_beta2_followups": 150,      # estimate (2026-11-11): two nodes, several restarts (beta2 wallet follow-ups)
    "wallet_beta2_followups2": 240,     # estimate (2026-11-12): three nodes, YED activation, Sapling proofs (follow-ups, second round)
    "vault_lock_from": 240,             # measured 2026-11-11 (232 s, laptop): four funding paths, SLH-DSA signing, a reorg
    "yellowback_pricefeed": 150,
    "yellowback_quote": 150,
    "wallet": 150,
    "yellowback_rpc_contract": 120,
    "vault_upgrade": 90,
    "vault_activation_restart": 90,     # estimate: seven nodes, eighteen starts
    "yellowback_framework_smoke": 60,
    "rawtransactions": 60,
    "mempool_reorg": 40,
    "mempool_tx_expiry": 40,
    "reorg_limit": 40,
    "reindex": 40,
    "txn_doublespend": 30,
    "wallet_balance_by_type": 90,       # estimate (2026-11-10): two nodes, one restart, two reorgs
    "wallet_gettransaction_fee": 120,   # estimate (2026-11-13): two nodes, nine sends, Sapling proofs
    "value_pools_by_type": 150,         # estimate (2026-11-15): two nodes, five restarts (one -reindex), two reorgs
    "wallet_getnewaddress_type": 30,    # estimate (2026-11-10): one node, no transactions
    "getrawtransaction_insight_pq": 45, # estimate (2026-11-15): one node, a clean 206-block chain, three spends
    "wallet_yed_held_guard": 150,       # estimate (2026-11-11): several restarts, three copied wallets
    "wallet_yed_output_guard": 400,     # estimate (2026-11-12): the cancel_limit run, two copied datadirs
    "pqready_presplit_chain": 30,       # measured 2026-12-12 (10 s, laptop): three node starts, 218 recorded blocks replayed twice
    # The PQREADY coinbase rule's scripts: measured 2026-12-12 on a laptop (66, 62, 45, 155, 18 and 120 s), doubled.
    "pqready_coinbase":         130,
    "pqready_coinbase_heights": 125,
    "pqready_coinbase_scheme":  90,
    "pqready_coinbase_tag":     310,
    "pqready_mining_key":       40,
    "pq_features_peer_minimum":  90,
    "pqready_mining_live":      240,
    # Not written yet (6.25.0-beta7): the package that writes one replaces its number with a measurement.
    "pq_shared_blocks":             1,
    "pq_shared_relay":              1,
    "signrawtransaction_pq_shared": 1,
    "wallet_pq_shared":             1,
    "yellowback_pq_shared":         1,
    "pq_multisig_policy":           1,
    "pq_multisig_wallet":           1,
    "pq_multisig_sign":             1,
    "pq_index_forms":               1,
    "yugen_refuse": 30,                 # measured (2026-11-25): two short node starts, no chain
    "zmq_concurrent_test": 100,         # 45 s stress + the window build (2026-10-11, M-series laptop)
    # Not measured yet: DEFAULT written out (2026-11-11), so the split is unchanged and the audit's
    # registration leg can require a row for every push-tier script the fork owns. Replace with a measurement.
    "lightwalletd_only":        240,
    "pqready_same_height":      240,
    "pqready_then_vault":       240,
    "pqready_vault_reorg":      240,
    "stopatheight":             240,
    "testnet_ceremony":         240,
    "vault_dos":                240,
    "vault_policy":             240,
    "vault_pq":                 240,
    "vault_pq_relay":           240,
    "vault_pq_reorg":           240,
    "vault_pq_wallet":          240,
    "vault_pq_wallet_restore":  240,
    "vault_refee":              240,
    "vault_undo_prune":         240,
    "wallet_pq_address":        240,
    "wallet_pq_coinbase_spend": 150,    # measured 2026-11-16 (96 s, laptop): four nodes, two chains of 113 blocks, 30 Sapling proofs
    "wallet_pq_shieldcoinbase": 90,     # measured 2026-11-18 (about 50 s, laptop): two nodes, 215 blocks, five shieldings
    "wallet_spent_notify_lag":  90,     # measured 2026-12-23 (54 s, loaded laptop): one node, 125 blocks, nine Sapling transactions
    "addressindex_disconnect_height": 60,   # not measured: estimate (one node, a short chain and one disconnect)
    "getcoinbasetemplatefor":   90,     # measured 2026-11-15 (53 s, laptop): three nodes, 130 blocks, 28 Sapling proofs, a 2 MB block
    "ycash_bootstrap":          240,
    "ycash_ydf_mandate_end":    30,     # estimate (2026-11-15): two nodes, six blocks, two raw submissions
    "ycash_ydf_default":        30,     # measured 2026-11-15 (17 s, laptop): two nodes, 107 blocks, two sends
    "yellowback_attest_bond":   240,
    "yellowback_attest_evict":  240,
    "yellowback_attest_live":   240,
    "yellowback_attest_rejoin":  240,
    "yellowback_cancel_limit":  240,
    "yellowback_fees":          240,
    "yellowback_fees_reaccept":  240,
    "yellowback_lightwalletd":  240,
    "yellowback_pq":            240,
    "yellowback_pq_dayone":     240,
    "yellowback_tag_v2":        300,
    "yellowback_tag_v2_falcon": 240,    # estimate (2026-11-19): six nodes, ~240 blocks, one hand-solved block, one mint
    "z_validateaddress_nowallet":  240,
}
DEFAULT = 240


def split(names, n):
    """Return n lists (some possibly empty when there are fewer names than shards)."""
    order = sorted(dict.fromkeys(names), key=lambda s: (-WEIGHTS.get(s, DEFAULT), s))
    shards = [[] for _ in range(n)]
    load = [0] * n
    for name in order:
        k = min(range(n), key=lambda i: (load[i], i))
        shards[k].append(name)
        load[k] += WEIGHTS.get(name, DEFAULT)
    return shards, load


def check(names):
    rc = 0
    uniq = list(dict.fromkeys(names))
    if len(uniq) != len(names):
        dup = sorted({s for s in names if names.count(s) > 1})
        print("duplicate names in the CI lists: %s" % " ".join(dup))
        rc = 1
    for n in range(1, 9):
        shards, _ = split(names, n)
        flat = [s for sh in shards for s in sh]
        if sorted(flat) != sorted(uniq):
            print("N=%d: the shards do not partition the list" % n)
            rc = 1
        if len(uniq) >= n and any(not sh for sh in shards):
            print("N=%d: an empty shard although %d names remain" % (n, len(uniq)))
            rc = 1
    unknown = [s for s in uniq if s not in WEIGHTS]
    if unknown:
        print("warning: no measured weight (counted as %d s): %s" % (DEFAULT, " ".join(unknown)))
    if rc == 0:
        print("shards: %d names partition cleanly for N = 1..8" % len(uniq))
    return rc


def main(argv):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--shard", type=int)
    p.add_argument("--of", type=int)
    p.add_argument("--plan", type=int)
    p.add_argument("--check", action="store_true")
    p.add_argument("names", nargs="*")
    a = p.parse_args(argv)
    # A quoted list ("$YELLOWBACK_SCRIPTS") and separate words mean the same.
    a.names = [w for arg in a.names for w in arg.split()]
    if not a.names:
        p.error("no names")
    if a.check:
        return check(a.names)
    if a.plan:
        shards, load = split(a.names, a.plan)
        for k, (sh, t) in enumerate(zip(shards, load), 1):
            print("shard %d/%d  ~%4d s serial  %s" % (k, a.plan, t, " ".join(sh)))
        return 0
    if a.shard is None or a.of is None or not 1 <= a.shard <= a.of:
        p.error("--shard K --of N with 1 <= K <= N")
    shards, _ = split(a.names, a.of)
    print(" ".join(shards[a.shard - 1]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
