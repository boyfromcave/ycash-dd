#!/usr/bin/env python3
# Copyright (c) 2026 The Ycash developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://www.opensource.org/licenses/mit-license.php .

"""
A chain mined before the PQREADY slot existed stays valid: the recorded chain, replayed.

``golden/pqready_presplit_chain.json.gz`` is a regtest chain mined by a ycashd built from the commit
before the split (it knows a Vault height and no PQREADY slot): a set, vaults with an SLH-DSA owner,
an owner spend, a TX_PQPKH payment and its spend, all in the Vault epoch. The fixture holds the
blocks and what the old binary said about them (``test_framework/presplit_chain.py``). This test
needs no second binary:

1. A node with the recorded arguments (a Vault height alone; this binary implies PQREADY at the same
   height) takes every block and gives the old binary's answers: block hashes, UTXO set hash, vault
   and set state, the branch ID in force.
2. So does a node with PQREADY and Vault both named at that height (a compiled schedule's form).
3. The control: with PQREADY ten blocks below the recorded Vault height the same blocks are refused
   inside the PQREADY epoch, which they were not mined under. A replay that could not tell the
   schedules apart would pass 1 and 2 for nothing.

Recording (after a deliberate change of the harness chain only; the commit is the one before the split):

    PQREADY_BASE_YCASHD=<old ycashd> PQREADY_BASE_COMMIT=<its commit> \\
    PQREADY_RECORD_CHAIN=$PWD/qa/rpc-tests/golden/pqready_presplit_chain.json.gz \\
    BITCOIND=<ycashd> python qa/rpc-tests/pqready_same_height.py

    BITCOIND=<ycashd> python qa/rpc-tests/pqready_presplit_chain.py --portseed=<n>
"""

import os

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    PQREADY_BRANCH_ID, VAULT_BRANCH_ID, assert_equal, initialize_chain_clean, nuparams, start_nodes,
)
from test_framework import presplit_chain

FIXTURE = os.path.join(os.path.dirname(os.path.realpath(__file__)), 'golden', 'pqready_presplit_chain.json.gz')
PQ, VAULT = '%08x' % PQREADY_BRANCH_ID, '%08x' % VAULT_BRANCH_ID
EARLY = 10


class PQReadyPresplitChainTest(BitcoinTestFramework):

    def __init__(self):
        super().__init__()
        self.num_nodes = 3
        self.setup_clean_chain = True

    def setup_chain(self):
        initialize_chain_clean(self.options.tmpdir, self.num_nodes)

    def setup_network(self, split=False):
        self.doc = presplit_chain.load(FIXTURE)
        self.activation = self.doc['activation']
        recorded = list(self.doc['args'])
        assert nuparams(VAULT_BRANCH_ID, self.activation) in recorded and not any(PQ in a for a in recorded), recorded
        # The nodes are not connected: each judges the blocks by itself.
        self.nodes = start_nodes(self.num_nodes, self.options.tmpdir, extra_args=[
            recorded,
            recorded + [nuparams(PQREADY_BRANCH_ID, self.activation)],
            recorded + [nuparams(PQREADY_BRANCH_ID, self.activation - EARLY)],
        ])
        self.is_network_split = True

    def run_test(self):
        doc = self.doc
        print('the recorded chain: %d blocks, mined by %s %s, Vault at %d' % (
            doc['tip_height'], doc['mined_by_subversion'], doc['mined_by_commit'][:12], self.activation))
        assert doc['tip_height'] > self.activation and len(doc['vaults']) >= 2 and len(doc['sets']) == 1
        assert_equal(doc['consensus'], {'chaintip': VAULT, 'nextblock': VAULT})

        for i, label in ((0, 'a Vault height alone (PQREADY implied)'), (1, 'PQREADY and Vault both named')):
            print('%d. %s' % (i + 1, label))
            node = self.nodes[i]
            upgrades = node.getblockchaininfo()['upgrades']
            assert_equal(upgrades[PQ]['activationheight'], self.activation)
            assert_equal(upgrades[VAULT]['activationheight'], self.activation)
            height, _ = presplit_chain.replay(node, doc)
            assert_equal(height, doc['tip_height'])
            got = presplit_chain.answers(node)
            assert_equal(presplit_chain.differences(doc, got), [])
            assert_equal(node.vault_getinfo()['branchid'], VAULT)
            print('   %d blocks accepted: the same hashes, UTXO set hash %s, %d vault(s), %d set(s)' % (
                height, got['utxo']['hash_serialized'], len(got['vaults']), len(got['sets'])))

        print('3. the control: PQREADY at %d, below the recorded Vault height' % (self.activation - EARLY))
        node = self.nodes[2]
        height, refusal = presplit_chain.replay(node, doc, stop_on_refusal=True)
        assert refusal is not None, 'a chain mined with no PQREADY epoch was accepted under one'
        assert self.activation - EARLY <= height < self.activation, (height, refusal)
        assert_equal(node.getblockchaininfo()['consensus']['nextblock'], PQ)
        print('   refused at block %s; the tip stays at %d, in the PQREADY epoch' % (refusal, height))
        print('pqready_presplit_chain OK')


if __name__ == '__main__':
    PQReadyPresplitChainTest().main()
