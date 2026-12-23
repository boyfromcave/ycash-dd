#!/usr/bin/env python3
# Copyright (c) 2026 The Ycash developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://www.opensource.org/licenses/mit-license.php .

"""
A recorded regtest chain, mined by a node binary from before a consensus change, and what that
binary said about it.

The fixture is one gzip'd JSON document: the node arguments the chain was mined under, every block
in order (hex), and the recording node's answers at the tip (block hashes, the UTXO set hash, the
vault and set state). A test replays the blocks into a node of the current binary with
``submitblock`` and compares the answers, so "the new binary judges the old chain as the old binary
did" is tested without a second binary in the build.

The format names no node line: ycash-dd and ycash6 each record their own chain (their regtest
parameters differ) with their own pre-change binary, and read it with this module.

    record(path, node, args, activation, commit)   write the fixture from a running node
    load(path)                                     the document
    replay(node, doc)                              submit every block; returns the node's answers
    answers(node, height)                          the compared answers of a node at a height
"""

import gzip
import json

FORMAT = 1
COMPARED = ('tip_height', 'hashes', 'utxo', 'vaults', 'sets', 'consensus')


def _plain(value):
    """JSON types only (the RPC proxy returns amounts as Decimal): what a fixture holds after a round trip."""
    return json.loads(json.dumps(value, default=str, sort_keys=True))


def answers(node, height=None):
    """What a node says about its chain: the compared part of a fixture."""
    tip = node.getblockcount() if height is None else height
    info = node.gettxoutsetinfo()
    return _plain({
        'tip_height': tip,
        'hashes': [node.getblockhash(h) for h in range(tip + 1)],
        'utxo': {'hash_serialized': info['hash_serialized'], 'txouts': info['txouts'],
                 'total_amount': str(info['total_amount'])},
        'vaults': node.vault_list({}),
        'sets': node.set_list(),
        'consensus': node.getblockchaininfo()['consensus'],
    })


def record(path, node, args, activation, commit=''):
    doc = {
        'format': FORMAT,
        'about': 'A regtest chain mined by a ycashd from before the PQREADY slot (a Vault height alone), '
                 'replayed by qa/rpc-tests/pqready_presplit_chain.py',
        'mined_by_commit': commit,
        'mined_by_subversion': node.getnetworkinfo()['subversion'],
        'args': list(args),
        'activation': activation,
    }
    doc.update(answers(node))
    doc['blocks'] = [node.getblock(h, 0) for h in doc['hashes'][1:]]
    # mtime=0 and sorted keys: the same chain always writes the same bytes.
    with open(path, 'wb') as raw:
        with gzip.GzipFile(fileobj=raw, mode='wb', mtime=0, filename='') as fh:
            fh.write(json.dumps(doc, sort_keys=True, indent=0).encode('ascii'))
    return doc


def load(path):
    with gzip.open(path, 'rb') as fh:
        doc = json.loads(fh.read().decode('ascii'))
    assert doc['format'] == FORMAT, 'fixture format %r, this module reads %d' % (doc['format'], FORMAT)
    assert len(doc['blocks']) == doc['tip_height'] == len(doc['hashes']) - 1
    return doc


def replay(node, doc, stop_on_refusal=False):
    """Give the node every block of the fixture in order. Returns (height reached, the first refusal or None)."""
    for height, block in enumerate(doc['blocks'], 1):
        result = node.submitblock(block)
        if result is not None:
            if stop_on_refusal:
                return node.getblockcount(), '%d: %s' % (height, result)
            raise AssertionError('block %d of the recorded chain refused: %s' % (height, result))
    return node.getblockcount(), None


def differences(doc, got):
    """The compared fields in which a node's answers differ from the fixture's."""
    return [key for key in COMPARED if doc[key] != got[key]]
