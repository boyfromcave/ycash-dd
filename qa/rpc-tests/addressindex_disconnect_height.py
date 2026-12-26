#!/usr/bin/env python3
# Copyright (c) 2026 The Ycash developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://www.opensource.org/licenses/mit-license.php .

"""
getaddressutxos after the block that spent an output is disconnected: the height of the restored row.

DisconnectBlock restores the row of the unspent index with the height kept in the undo data, and the undo data
keeps a height only for the last output of a transaction to be spent (CTxInUndo). So a restored output of a
transaction that still has another unspent output is listed with "height": 0, not with the height of its block.
The balance, the amount, the script and the outpoint are right. A later connect of a block does not change the row.

This is older than the index types of the post-quantum forms and the same for every type (the line is in
DisconnectBlock, main.cpp, "restore unspent index"). The test pins today's answer, so that a change of it is seen.

    BITCOIND=<ycashd> python3 -u qa/rpc-tests/addressindex_disconnect_height.py --srcdir=<src> --tmpdir=<dir> --portseed=<n>
"""

from decimal import Decimal

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, start_nodes


class AddressIndexDisconnectHeightTest(BitcoinTestFramework):

    def __init__(self):
        super().__init__()
        self.num_nodes = 1
        self.setup_clean_chain = True

    def setup_network(self, split=False):
        self.nodes = start_nodes(1, self.options.tmpdir, [['-txindex', '-experimentalfeatures', '-insightexplorer']])
        self.is_network_split = False

    def run_test(self):
        node = self.nodes[0]
        node.generate(105)
        a, b = node.getnewaddress(), node.getnewaddress()

        # One transaction pays a and b; its block is the height the index should name.
        funding = node.sendmany("", {a: Decimal('1'), b: Decimal('2')})
        node.generate(1)
        created = node.getblockcount()
        rows = node.getaddressutxos({"addresses": [a, b]})
        assert_equal(sorted((r['address'], r['height'], r['satoshis']) for r in rows),
                     sorted([(a, created, 100000000), (b, created, 200000000)]))
        row_a = [r for r in rows if r['address'] == a][0]

        # Spend the output of a alone: the output of b stays unspent, so the undo data keeps no height.
        raw = node.createrawtransaction([{"txid": funding, "vout": row_a['outputIndex']}], {node.getnewaddress(): Decimal('0.999')})
        signed = node.signrawtransaction(raw)
        assert signed['complete']
        node.sendrawtransaction(signed['hex'])
        spent_in = node.generate(1)[0]
        assert_equal(node.getaddressutxos({"addresses": [a]}), [])
        assert_equal(node.getaddressbalance({"addresses": [a]})['balance'], 0)

        node.invalidateblock(spent_in)
        assert_equal(node.getblockcount(), created)
        restored = node.getaddressutxos({"addresses": [a]})
        assert_equal(len(restored), 1)
        for key in ('address', 'txid', 'outputIndex', 'script', 'satoshis'):
            assert_equal(restored[0][key], row_a[key])
        assert_equal(node.getaddressbalance({"addresses": [a]})['balance'], 100000000)
        # Today's answer. The block of the output is `created`.
        assert_equal(restored[0]['height'], 0)
        # The untouched output of the same transaction keeps its height.
        assert_equal(node.getaddressutxos({"addresses": [b]})[0]['height'], created)

        # The block again: the row is spent as before.
        node.reconsiderblock(spent_in)
        assert_equal(node.getaddressutxos({"addresses": [a]}), [])


if __name__ == '__main__':
    AddressIndexDisconnectHeightTest().main()
