#!/usr/bin/env python3
# Copyright (c) 2014-2016 The Bitcoin Core developers
# Copyright (c) 2026 The Ycash developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://www.opensource.org/licenses/mit-license.php .
"""
rpc-tests.py - run regression test suite

This module calls down into individual test cases via subprocess. It will
forward all unrecognized arguments onto the individual test scripts.

RPC tests are disabled on Windows by default. Use --force to run them anyway.

For a description of arguments recognized by test scripts, see
`qa/pull-tester/test_framework/test_framework.py:BitcoinTestFramework.main`.

"""

import argparse
import configparser
import os
import time
import shutil
import sys
import subprocess
import tempfile
import re

SERIAL_SCRIPTS = [
    # These tests involve enough shielded spends (consuming all CPU
    # cores) that we can't run them in parallel.
    'mergetoaddress_sapling.py',
    'mergetoaddress_sprout.py',
    'wallet_shieldingcoinbase.py',
]

BASE_SCRIPTS= [
    # Yellowback overlay (fork-local; names must be listed here, the runner does not glob)
    'yellowback_index.py',
    # YED on the vault primitive (upgrade plan §15.10, U-21..U-24): the attestor set, mint into the
    # V template, owner redeem, claim into an intent, release, attestor cancel, an invalid mint
    # refused by the mempool and its block by every node (DoS 100), a reorg across a claim.
    # yellowback_activation, yellowback_enforcement and yellowback_attest_enforcement were removed
    # with the enforcement machinery they tested (§6).
    'yellowback_upgrade.py',
    'yellowback_mining.py',
    'yellowback_quote.py',
    'yellowback_rpc_contract.py',
    'yellowback_attest.py',
    'yellowback_attest_wallet.py',
    'yellowback_attest_bond.py',
    'yellowback_attest_evict.py',
    'yellowback_attest_rejoin.py',
    'yellowback_attest_live.py',
    'yellowback_lifecycle.py',
    'yellowback_wallet_lifecycle.py',
    'yellowback_void_mint.py',
    'yellowback_mint_armed.py',
    'yellowback_wallet_restore.py',
    'yellowback_claim.py',
    # Reorgs across the vault activation block and across a mint with a dependent transfer, restarts
    # against the saved totals, the owner-redeem / claim height boundaries (DigiByte v9.26.7 review).
    'yellowback_activation_reorg.py',
    'yellowback_reorg_restart.py',
    'yellowback_redeem_boundary.py',
    'yellowback_fees.py',
    'yellowback_fees_reaccept.py',
    'yellowback_interm.py',
    'yellowback_cancel_limit.py',     # the cancel-limit design (CAN-3 round 2: the held residual, R-1c)
    'yellowback_pq.py',
    'yellowback_pq_dayone.py',
    'yellowback_tag_v2.py',           # beta4 D-T1/D-T2: tag v2, a post-quantum payout key (price-feed.md §4.5 D-1, D-3..D-5, D-9)
    'yellowback_tag_v2_falcon.py',    # beta4 P1 follow-up: an FN-DSA payee is policy-gated on the Falcon height (init, miner, wallet draw)
    'yellowback_pricefeed.py',
    'yellowback_hardening.py',
    'wallet_yed_held_guard.py',      # beta2 item 32: the wallet-side has-held-YED guard beside H6
    'wallet_yed_output_guard.py',    # every kind of YED output (the claim cancel's refund too) against the wallet's sends
    'yellowback_stock_node.py',
    # The v2 framework's own smoke test (six stock nodes, no yed_* call); registered 2026-10-01
    # (audit I-1: it existed and was allow-listed by CI but never registered, so never run).
    'yellowback_framework_smoke.py',
    # The vault primitive (docs/plans/yellowback-upgrade-plan.md §15.9): UPGRADE_VAULT activation,
    # branch id in signing, CSV/BIP68 before and after, the 0xc0/0xc1 bytes before.
    'vault_upgrade.py',
    # What a restart keeps of the block index (RewindBlockIndex): an invalidated branch across an
    # activation block is erased whole and judged again; a never-connected one is kept. Byte-identical
    # on both lines (qa/yellowback-cross-line.manifest).
    'vault_activation_restart.py',
    # -stopatheight (testnet plan §4.3): a clean stop at exactly the height, mined and synced.
    # Byte-identical on both lines (qa/yellowback-cross-line.manifest).
    'stopatheight.py',
    # -ydf defaults to 0 (beta3 item 4): no fund output past the mandate, -ydf=5 pays 5 %, the mandate unchanged.
    'ycash_ydf_default.py',
    # The YDF mandate's end as a consensus boundary (beta3 item 5), at regtest's height.
    'ycash_ydf_mandate_end.py',
    # getcoinbasetemplatefor (beta3 item 3): a coinbase per payout address for a named template, exact amounts.
    'getcoinbasetemplatefor.py',
    # beta3: a post-quantum miner shields its coinbase with z_sendmany (mature only, shielded recipients, no change).
    'wallet_pq_coinbase_spend.py',
    'wallet_pq_shieldcoinbase.py',
    # ycash-bootstrap against a real node (testnet plan §4.4): a regtest bundle packed, a changed chunk
    # refused, the bundle restored by a real import. Byte-identical on both lines.
    'ycash_bootstrap.py',
    # The launch ceremony's regtest rehearsal (testnet plan §2.2): contrib/testnet/ceremony/ceremony
    # rehearse for fast and legacy. Byte-identical on both lines.
    'testnet_ceremony.py',
    # The set_* / vault_* RPCs end to end on three nodes (§15.8): sets, joins, lock, unlock,
    # release, cancel, owner spend, reorg across an act, restart reconciliation.
    'vault_rpc.py',
    'vault_rpc_contract.py',
    'vault_refee.py',
    # The primitive with raw transactions, cross-checked against VaultModel: set lifecycle, lock /
    # unlock / release / cancel, owner branches, dormancy, wind-down, rate limit, evictions,
    # reorg / undo, restart reconciliation; slashing; the wYEC bridge (P3), both signer shapes.
    'vault_primitive.py',
    'vault_pq.py',
    'vault_slashing.py',
    'vault_bridge.py',
    # A reorg below Falcon's height evicts Falcon (OP_CHECKPQSIG scheme 0x02) spends (quantum review F-1).
    'vault_pq_reorg.py',
    # PQREADY, the post-quantum signatures' own upgrade before Vault: the Falcon eviction with PQREADY alone;
    # PQREADY and Vault at one height (a chain with a Vault height alone reindexes unchanged); one after the
    # other with gaps 10 and 1.
    'vault_pq_reorg.py --pqready-only',
    'pqready_same_height.py',
    # The recorded chain of a ycashd from before the split (golden/pqready_presplit_chain.json.gz), replayed.
    'pqready_presplit_chain.py',
    'pqready_then_vault.py',
    'pqready_then_vault.py --gap=1',
    # Reorgs across both boundaries, a vault-shaped and an intent-shaped output made before Vault, -reindex.
    'pqready_vault_reorg.py',
    # The PQREADY coinbase rule: post-quantum coinbase spent without shielding (step 1), then required (step 2).
    'pqready_coinbase.py',
    'pqready_mining_key.py',          # no -mineraddress: the wallet's own post-quantum mining address from step 2
    'pqready_coinbase_tag.py',        # v1 and v2 price tags in the coinbases around step 2
    'pqready_coinbase_scheme.py',     # a coinbase does not pay a registered scheme that is not active (from step 1)
    'pq_features_peer_minimum.py',    # beta7: 270400 and 270300 as peer minimums, the options' refusals, getblockchaininfo.pqfeatures
    # beta7, still empty: shared signatures, Falcon multisig
    'pq_shared_blocks.py',
    'pq_shared_relay.py',
    'signrawtransaction_pq_shared.py',
    'wallet_pq_shared.py',
    'yellowback_pq_shared.py',
    'pq_multisig_policy.py',
    'pq_multisig_wallet.py',
    'pq_multisig_sign.py',
    'pq_index_forms.py',
    'pqready_coinbase_heights.py',    # start-up: the changed-height guard (-reindex), the founders' reward schedule rule
    'pqready_mining_live.py',         # a running miner across step 2: one generate call, a long poll, -mineraddress, a locked wallet
    # The vault database prunes its undo records UNDO_KEEP blocks back (audit 07/F-7): 4,100 blocks, restarts.
    'vault_undo_prune.py',
    # Template-spend relay policy with standardness enforced (-acceptnonstdtxn=0; audit 01/V-4).
    'vault_policy.py',
    # The mempool DoS score of a transaction spending a V or I: 0 only for set-state failures (audit 07/F-1).
    'vault_dos.py',
    # Yugen's branch id and version group are refused by name (ruling 18).
    'yugen_refuse.py',
    # An SLH-DSA spend that arrives before its parent is parked as an orphan (audit 07/F-6).
    'vault_pq_relay.py',
    # The node wallet's post-quantum keys (quantum plan Q5): vault_getnewowner, default PQ owners,
    # owner spends (selectors 2 / 3) at size-priced fees, TX_PQPKH coins, dump/import, encryption.
    'vault_pq_wallet.py',
    'vault_pq_wallet_restore.py',
    # vault_lock's funding address "from" (beta2 D-3): P2PKH, PQ (both schemes) and Sapling sources, a reorg,
    # the owner spend of each V, the refusals.
    'vault_lock_from.py',
    # Chain-wide plain-YEC post-quantum addresses rq…/sq… (D-Q-20, the SQ task): getnewaddress pq, pay / receive /
    # spend, the insight address index, vault_release to a wallet PQ key, z_importpqkey, -hdseedfile.
    'wallet_pq_address.py',
    # Balances and listings by address type (beta2 item 15): ECC / post-quantum (by scheme) / Sapling splits in
    # getwalletinfo and z_gettotalbalance, z_getbalance of a PQ address, the scheme in listings, unconfirmed rule.
    'wallet_balance_by_type.py',
    # beta3 item 1: gettransaction's fee for every funding shape (ECC, Sapling, post-quantum, mixed), amount unchanged.
    'wallet_gettransaction_fee.py',
    # The chain's transparent value pools by address type (beta3 item 2): transparentPools in getblock and
    # getblockchaininfo, sums, reorg, restart, the startup fill, -reindex, a node without undo data.
    'value_pools_by_type.py',
    # getnewaddress takes the address type first too (beta2 item 10): getnewaddress pq | pqslh | p2pkh.
    'wallet_getnewaddress_type.py',
    # beta2 D-2/D-6: z_sendmany and z_mergetoaddress between ECC, Sapling and PQ (both schemes), the address matrix.
    'wallet_address_matrix.py',
    # beta2 audit H1 / A-M2: a PQ send's fee cap at the RPC and the commit, no rebroadcast of a refused send; uneconomic PQ coins.
    'wallet_pq_fee_cap.py',
    # beta3 review S-1: a PQ z_sendmany keeps its coins locked while it signs (a merge is refused); no coin stays locked after.
    'wallet_pq_sendmany_lock.py',
    # beta3 item 6: vin[].address of an input spending an FN-DSA or SLH-DSA output (getrawtransaction, getblock 2, getblockdeltas).
    'getrawtransaction_insight_pq.py',
    # beta2 review M1/m2: a YED token at an ECC holder key (minted before Falcon) is never spent by the stock paths.
    'wallet_yed_ecc_token.py',
    'wallet_beta2_followups.py',
    'wallet_beta2_followups2.py',
    # Real pool software (yolo, Rust) driving a stratum miner through submitblock; SKIPs without
    # YOLO_BIN, which the fork's CI builds (role-pool-regtest-plan.md 3.5).
    'yellowback_stratum.py',
    # chain-viz (the read-only chain observer, Rust) over its HTTP API against the nodes' RPCs;
    # SKIPs without CHAINVIZ_BIN, which the fork's CI builds (chain-viz-plan.md C5).
    'yellowback_chainviz.py',
    # Scripts that are run by the travis build process
    # Longest test should go first, to favor running tests in parallel
    # vv Tests less than 5m vv
    'wallet.py',
    'wallet_shieldcoinbase_sprout.py',
    'sprout_sapling_migration.py',
    'remove_sprout_shielding.py',
    'zcjoinsplitdoublespend.py',
    # vv Tests less than 2m vv
    'zcjoinsplit.py',
    'mergetoaddress_mixednotes.py',
    'wallet_shieldcoinbase_sapling.py',
    'turnstile.py',
    'walletbackup.py',
    'zkey_import_export.py',
    'prioritisetransaction.py',
    'wallet_changeaddresses.py',
    'wallet_listreceived.py',
    'mempool_tx_expiry.py',
    'finalsaplingroot.py',
    'wallet_overwintertx.py',
    'wallet_persistence.py',
    'wallet_listnotes.py',
    # vv Tests less than 60s vv
    'fundrawtransaction.py',
    'reorg_limit.py',
    'mempool_limit.py',
    'p2p-fullblocktest.py',
    'paymentdisclosure.py',
    # vv Tests less than 30s vv
    'wallet_1941.py',
    'wallet_addresses.py',
    'wallet_anchorfork.py',
    'wallet_changeindicator.py',
    'wallet_import_export.py',
    'wallet_nullifiers.py',
    'wallet_sapling.py',
    'wallet_sendmany_any_taddr.py',
    'wallet_spent_notify_lag.py',
    'wallet_lock_during_send.py',
    'wallet_treestate.py',
    'listtransactions.py',
    'mempool_resurrect_test.py',
    'txn_doublespend.py',
    'txn_doublespend.py --mineblock',
    'getchaintips.py',
    'rawtransactions.py',
    'getrawtransaction_insight.py',
    'rest.py',
    'mempool_spendcoinbase.py',
    'mempool_reorg.py',
    'mempool_nu_activation.py',
    'httpbasics.py',
    'multi_rpc.py',
    'zapwallettxes.py',
    'proxy_test.py',
    'merkle_blocks.py',
    'signrawtransactions.py',
    'signrawtransaction_offline.py',
    'key_import_export.py',
    'nodehandling.py',
    'reindex.py',
    'addressindex.py',
    'addressindex_disconnect_height.py',
    'lightwalletd_only.py',
    'yellowback_lightwalletd.py',
    'z_validateaddress_nowallet.py',
    'spentindex.py',
    'timestampindex.py',
    'decodescript.py',
    'blockchain.py',
    'disablewallet.py',
    'keypool.py',
    'getblocktemplate.py',
    'bip65-cltv-p2p.py',
    'bipdersig-p2p.py',
    'p2p_nu_peer_management.py',
    'rewind_index.py',
    'p2p_txexpiry_dos.py',
    'p2p_txexpiringsoon.py',
    'p2p_node_bloom.py',
    'regtest_signrawtransaction.py',
    'shorter_block_times.py',
    'mining_shielded_coinbase.py',
    'coinbase_funding_streams.py',
    'framework.py',
    'sapling_rewind_check.py',
    'feature_zip221.py',
    'upgrade_golden.py',
    'post_heartwood_rollback.py',
    'feature_logging.py',
    'feature_walletfile.py',
    'wallet_parsing_amounts.py',
    'wallet_broadcast.py',
    'wallet_z_sendmany.py',
    'wallet_zero_value.py',
]

ZMQ_SCRIPTS = [
    # ZMQ test can only be run if bitcoin was built with zmq-enabled.
    # call rpc_tests.py with -nozmq to explicitly exclude these tests.
    "zmq_test.py",
    # The publishers are driven from several threads on one socket; the test keeps a subscriber
    # attached while blocks and transactions churn (src/zmq/zmqpublishnotifier.cpp cs_zmqSend).
    "zmq_concurrent_test.py"]

EXTENDED_SCRIPTS = [
    # yellowback_reorg_stress.py was retired on 2026-10-01 (audit I-1; ycash6 plan P-7): it was still
    # the v1 federation script and could not run. Reorgs are exercised by index, lifecycle,
    # enforcement, mining, void_mint, activation, stock_node and the three attest scripts.
    # Needs a release build of contrib/yellowback/attest (Rust); it SKIPs without one, so it is
    # nightly rather than a merge gate (v3 plan Phase A4).
    'yellowback_attest_agent.py',
    # The cancel-limit design's safety brake automated (CAN-2 + C4b, owner 2026-10-13): four agents cancel a
    # wrong-price claim twice (1, then 2 co-signatures, a leader takeover) and leave an honest one alone; same binary.
    'yellowback_cancel_agent.py',
    'yellowback_cancel_agent_light.py',
    # The devnet's role presets end to end (role-based regtest plan, R7): drives the devnet
    # script itself, needs the same Rust binary, SKIPs without it; ~30 minutes.
    'yellowback_devnet_roles.py',
    # The devnet on the vault upgrade (upgrade plan §4, §5): upgrade-walk's core and the WYEC bridge
    # persona through the devnet script; same Rust binary, SKIPs without it; < 10 minutes.
    'yellowback_devnet_upgrade.py',
    'yellowback_sapling.py',
    'yellowback_stockparity.py',
    # -prune keeps every block from the vault prune floor (H_V - 288; workspace pruning assessment PR-2): two nodes,
    # about 1.8 GB of disk and 15-30 minutes, so nightly, as pruning.py.
    'vault_prune_floor.py',
    # These tests are not run by the travis build process.
    # Longest test should go first, to favor running tests in parallel
    'pruning.py',
    # vv Tests less than 20m vv
    'smartfees.py',
    # vv Tests less than 5m vv
    # vv Tests less than 2m vv
    'getblocktemplate_longpoll.py',
    # vv Tests less than 60s vv
    'rpcbind_test.py',
    # vv Tests less than 30s vv
    'getblocktemplate_proposals.py',
    'forknotify.py',
    'hardforkdetection.py',
    'invalidateblock.py',
    'receivedby.py',
    'maxblocksinflight.py',
    'invalidblockrequest.py',
#    'forknotify.py',
    'p2p-acceptblock.py',
    'maxuploadtarget.py',
    'wallet_db_flush.py',
]

ALL_SCRIPTS = SERIAL_SCRIPTS + BASE_SCRIPTS + ZMQ_SCRIPTS + EXTENDED_SCRIPTS

def main():
    # Parse arguments and pass through unrecognised args
    parser = argparse.ArgumentParser(add_help=False,
                                     usage='%(prog)s [rpc-test.py options] [script options] [scripts]',
                                     description=__doc__,
                                     epilog='''
    Help text and arguments for individual test script:''',
                                     formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument('--coverage', action='store_true', help='generate a basic coverage report for the RPC interface')
    parser.add_argument('--exclude', '-x', help='specify a comma-seperated-list of scripts to exclude. Do not include the .py extension in the name.')
    parser.add_argument('--extended', action='store_true', help='run the extended test suite in addition to the basic tests')
    parser.add_argument('--force', '-f', action='store_true', help='run tests even on platforms where they are disabled by default (e.g. windows).')
    parser.add_argument('--help', '-h', '-?', action='store_true', help='print help text and exit')
    parser.add_argument('--jobs', '-j', type=int, default=4, help='how many test scripts to run in parallel. Default=4.')
    parser.add_argument('--nozmq', action='store_true', help='do not run the zmq tests')
    # Yellowback (audit 04/F-1, 04/N-4): CI refuses a script that passes by printing SKIP.
    parser.add_argument('--fail-on-skip', action='store_true', help='treat a script that prints a SKIP line as failed')
    args, unknown_args = parser.parse_known_args()

    # Create a set to store arguments and create the passon string
    tests = set(arg for arg in unknown_args if arg[:2] != "--")
    passon_args = [arg for arg in unknown_args if arg[:2] == "--"]

    # Read config generated by configure.
    config = configparser.ConfigParser()
    config.read_file(open(os.path.dirname(__file__) + "/tests_config.ini"))

    enable_wallet = config["components"].getboolean("ENABLE_WALLET")
    enable_utils = config["components"].getboolean("ENABLE_UTILS")
    enable_bitcoind = config["components"].getboolean("ENABLE_BITCOIND")
    enable_zmq = config["components"].getboolean("ENABLE_ZMQ") and not args.nozmq

    if config["environment"]["EXEEXT"] == ".exe" and not args.force:
        # https://github.com/bitcoin/bitcoin/commit/d52802551752140cf41f0d9a225a43e84404d3e9
        # https://github.com/bitcoin/bitcoin/pull/5677#issuecomment-136646964
        print("Tests currently disabled on Windows by default. Use --force option to enable")
        sys.exit(0)

    if not (enable_wallet and enable_utils and enable_bitcoind):
        print("No rpc tests to run. Wallet, utils, and bitcoind must all be enabled")
        print("Rerun `configure` with -enable-wallet, -with-utils and -with-daemon and rerun make")
        sys.exit(0)

    # python3-zmq may not be installed. Handle this gracefully and with some helpful info
    if enable_zmq:
        try:
            import zmq
            zmq # Silences pyflakes
        except ImportError:
            print("ERROR: \"import zmq\" failed. Use -nozmq to run without the ZMQ tests."
                  "To run zmq tests, see dependency info in /qa/README.md.")
            raise

    # Build list of tests
    if tests:
        # Individual tests have been specified. Run specified tests that exist
        # in the ALL_SCRIPTS list. Accept the name with or without .py extension.
        test_list = [t for t in ALL_SCRIPTS if
                (t in tests or re.sub(".py$", "", t) in tests)]

        print("Running individually selected tests: ")
        for t in test_list:
            print("\t" + t)
    else:
        # No individual tests have been specified. Run base tests, and
        # optionally ZMQ tests and extended tests.
        test_list = SERIAL_SCRIPTS + BASE_SCRIPTS
        if enable_zmq:
            test_list += ZMQ_SCRIPTS
        if args.extended:
            test_list += EXTENDED_SCRIPTS
            # TODO: BASE_SCRIPTS and EXTENDED_SCRIPTS are sorted by runtime
            # (for parallel running efficiency). This combined list will is no
            # longer sorted.

    # Remove the test cases that the user has explicitly asked to exclude.
    if args.exclude:
        for exclude_test in args.exclude.split(','):
            if exclude_test + ".py" in test_list:
                test_list.remove(exclude_test + ".py")

    if not test_list:
        print("No valid test scripts specified. Check that your test is in one "
              "of the test lists in rpc-tests.py, or run rpc-tests.py with no arguments to run all tests")
        sys.exit(0)

    if args.help:
        # Print help for rpc-tests.py, then print help of the first script and exit.
        parser.print_help()
        subprocess.check_call((config["environment"]["SRCDIR"] + '/qa/rpc-tests/' + test_list[0]).split() + ['-h'])
        sys.exit(0)

    run_tests(test_list, config["environment"]["SRCDIR"], config["environment"]["BUILDDIR"], config["environment"]["EXEEXT"], args.jobs, args.coverage, passon_args, args.fail_on_skip)

# Yellowback (audit 04/F-1, 04/N-4): a script that cannot run its assertions (an optional helper
# binary or compiler is missing) prints a line starting with "SKIP" and exits 0. Such a line at
# column 0 marks the run as skipped; "interm: SKIP: ..." mid-line (yellowback_devnet_upgrade.py)
# is a deliberate value and does not. Under --fail-on-skip a skipped script fails the run.
SKIP_LINE = re.compile(r'^SKIP\b')

def classify(stdout, stderr, returncode):
    """Return (passed, skipped) for a finished test script."""
    passed = stderr == "" and returncode == 0
    skipped = passed and any(SKIP_LINE.match(line) for line in stdout.splitlines())
    return passed, skipped

def run_tests(test_list, src_dir, build_dir, exeext, jobs=1, enable_coverage=False, args=[], fail_on_skip=False):
    BOLD = ("","")
    if os.name == 'posix':
        # primitive formatting on supported
        # terminal via ANSI escape sequences:
        BOLD = ('\033[0m', '\033[1m')

    #Set env vars
    if "BITCOIND" not in os.environ:
        os.environ["BITCOIND"] = build_dir + '/src/ycashd' + exeext

    tests_dir = src_dir + '/qa/rpc-tests/'

    flags = ["--srcdir={}/src".format(build_dir)] + args
    # Yellowback (plan v3 section 6.0 item 1, R16): a --cachedir/--portseed the user passed wins
    # over the runner's own, so two runners in one worktree can isolate their chains and ports.
    if not any(a.startswith("--cachedir=") for a in args):
        flags.append("--cachedir=%s/qa/cache" % build_dir)

    if enable_coverage:
        coverage = RPCCoverage()
        flags.append(coverage.flag)
        print("Initializing coverage directory at %s\n" % coverage.dir)
    else:
        coverage = None

    if len(test_list) > 1 and jobs > 1:
        # Populate cache
        subprocess.check_output([tests_dir + 'create_cache.py'] + flags)

    #Run Tests
    all_passed = True
    time_sum = 0
    time0 = time.time()

    job_queue = RPCTestHandler(jobs, tests_dir, test_list, flags)

    max_len_name = len(max(test_list, key=len))
    results = BOLD[1] + "%s | %s | %s | %s\n\n" % ("TEST".ljust(max_len_name), "PASSED", "SKIPPED", "DURATION") + BOLD[0]
    any_skipped = False
    for _ in range(len(test_list)):
        (name, stdout, stderr, passed, skipped, duration) = job_queue.get_next()
        all_passed = all_passed and passed and not (skipped and fail_on_skip)
        any_skipped = any_skipped or skipped
        time_sum += duration

        print('\n' + BOLD[1] + name + BOLD[0] + ":")
        print('' if passed and not skipped else stdout + '\n', end='')
        print('' if stderr == '' else 'stderr:\n' + stderr + '\n', end='')
        if skipped:
            print("%sSkipped: %s%s%s" % (BOLD[1], name, " (fails under --fail-on-skip)" if fail_on_skip else "", BOLD[0]))
        print("Pass: %s%s%s, Duration: %s s\n" % (BOLD[1], passed, BOLD[0], duration))

        results += "%s | %s | %s | %s s\n" % (name.ljust(max_len_name), str(passed).ljust(6), str(skipped).ljust(7), duration)

    results += BOLD[1] + "\n%s | %s | %s | %s s (accumulated)" % ("ALL".ljust(max_len_name), str(all_passed).ljust(6), str(any_skipped).ljust(7), time_sum) + BOLD[0]
    print(results)
    print("\nRuntime: %s s" % (int(time.time() - time0)))

    if coverage:
        coverage.report_rpc_coverage()

        print("Cleaning up coverage data")
        coverage.cleanup()

    sys.exit(not all_passed)

class RPCTestHandler:
    """
    Trigger the testscrips passed in via the list.
    """

    def __init__(self, num_tests_parallel, tests_dir, test_list=None, flags=None):
        assert(num_tests_parallel >= 1)
        self.num_jobs = num_tests_parallel
        self.tests_dir = tests_dir
        self.test_list = test_list
        self.flags = flags
        self.num_running = 0
        # In case there is a graveyard of zombie bitcoinds, we can apply a
        # pseudorandom offset to hopefully jump over them.
        # (625 is PORT_RANGE/MAX_NODES)
        self.portseed_offset = int(time.time() * 1000) % 625
        self.jobs = []

    def get_next(self):
        while self.num_running < self.num_jobs and self.test_list:
            # Add tests
            self.num_running += 1
            t = self.test_list.pop(0)
            port_seed = ["--portseed={}".format(len(self.test_list) + self.portseed_offset)]
            if any(a.startswith("--portseed=") for a in self.flags):
                port_seed = []
            log_stdout = tempfile.SpooledTemporaryFile(max_size=2**16)
            log_stderr = tempfile.SpooledTemporaryFile(max_size=2**16)
            self.jobs.append((t,
                              time.time(),
                              subprocess.Popen((self.tests_dir + t).split() + self.flags + port_seed,
                                               universal_newlines=True,
                                               stdout=log_stdout,
                                               stderr=log_stderr),
                              log_stdout,
                              log_stderr))
            # Run serial scripts on their own. We always run these first,
            # so we won't have added any other jobs yet.
            if t in SERIAL_SCRIPTS:
                break
        if not self.jobs:
            raise IndexError('pop from empty list')
        while True:
            # Return first proc that finishes
            time.sleep(.5)
            for j in self.jobs:
                (name, time0, proc, log_out, log_err) = j
                if proc.poll() is not None:
                    log_out.seek(0), log_err.seek(0)
                    [stdout, stderr] = [l.read().decode('utf-8') for l in (log_out, log_err)]
                    log_out.close(), log_err.close()
                    (passed, skipped) = classify(stdout, stderr, proc.returncode)
                    self.num_running -= 1
                    self.jobs.remove(j)
                    return name, stdout, stderr, passed, skipped, int(time.time() - time0)
            print('.', end='', flush=True)


class RPCCoverage(object):
    """
    Coverage reporting utilities for pull-tester.

    Coverage calculation works by having each test script subprocess write
    coverage files into a particular directory. These files contain the RPC
    commands invoked during testing, as well as a complete listing of RPC
    commands per `bitcoin-cli help` (`rpc_interface.txt`).

    After all tests complete, the commands run are combined and diff'd against
    the complete list to calculate uncovered RPC commands.

    See also: qa/rpc-tests/test_framework/coverage.py

    """
    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="coverage")
        self.flag = '--coveragedir=%s' % self.dir

    def report_rpc_coverage(self):
        """
        Print out RPC commands that were unexercised by tests.

        """
        uncovered = self._get_uncovered_rpc_commands()

        if uncovered:
            print("Uncovered RPC commands:")
            print("".join(("  - %s\n" % i) for i in sorted(uncovered)))
        else:
            print("All RPC commands covered.")

    def cleanup(self):
        return shutil.rmtree(self.dir)

    def _get_uncovered_rpc_commands(self):
        """
        Return a set of currently untested RPC commands.

        """
        # This is shared from `qa/rpc-tests/test-framework/coverage.py`
        reference_filename = 'rpc_interface.txt'
        coverage_file_prefix = 'coverage.'

        coverage_ref_filename = os.path.join(self.dir, reference_filename)
        coverage_filenames = set()
        all_cmds = set()
        covered_cmds = set()

        if not os.path.isfile(coverage_ref_filename):
            raise RuntimeError("No coverage reference found")

        with open(coverage_ref_filename, 'r', encoding='utf8') as f:
            all_cmds.update([i.strip() for i in f.readlines()])

        for root, dirs, files in os.walk(self.dir):
            for filename in files:
                if filename.startswith(coverage_file_prefix):
                    coverage_filenames.add(os.path.join(root, filename))

        for filename in coverage_filenames:
            with open(filename, 'r', encoding='utf8') as f:
                covered_cmds.update([i.strip() for i in f.readlines()])

        return all_cmds - covered_cmds


if __name__ == '__main__':
    main()
