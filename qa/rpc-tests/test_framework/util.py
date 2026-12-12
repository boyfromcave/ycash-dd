#!/usr/bin/env python3
# Copyright (c) 2014-2016 The Bitcoin Core developers
# Copyright (c) 2026 The Ycash developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://www.opensource.org/licenses/mit-license.php .


#
# Helpful routines for regression testing
#

import os
import sys

from binascii import hexlify, unhexlify
from base64 import b64encode
from decimal import Decimal, ROUND_DOWN
import json
import http.client
import random
import shutil
import subprocess
import tarfile
import tempfile
import time
import re
import errno

from . import coverage
from .authproxy import AuthServiceProxy, JSONRPCException

DEFAULT_FEE = Decimal('0.00001')
DEFAULT_FEE_ZATS = 1000

COVERAGE_DIR = None
PRE_BLOSSOM_BLOCK_TARGET_SPACING = 150
POST_BLOSSOM_BLOCK_TARGET_SPACING = 75

SPROUT_BRANCH_ID = 0x00000000
OVERWINTER_BRANCH_ID = 0x5BA81B19
SAPLING_BRANCH_ID = 0x76B809BB
BLOSSOM_BRANCH_ID = 0x2BB40E60
HEARTWOOD_BRANCH_ID = 0xF5B9230B
CANOPY_BRANCH_ID = 0xE9FF75A6
NU5_BRANCH_ID = 0xF919A198
# The Ycash vault primitive (docs/plans/yellowback-upgrade-plan.md section 15.1): regtest
# activates it with nuparams(VAULT_BRANCH_ID, height); signers after activation sign with it.
VAULT_BRANCH_ID = 0x6D5B7A31
# PQREADY (UPGRADE_PQREADY), the post-quantum transparent signatures' own upgrade, directly before
# Vault: nuparams(PQREADY_BRANCH_ID, h). nuparams(VAULT_BRANCH_ID, h) alone implies it at the same
# height on regtest (the epoch at h is then Vault's and this ID is in force at no height). A signer
# reads the ID to use from the node (signing_branch_id), never from these constants.
PQREADY_BRANCH_ID = 0x50515231
# The testnet shadow fork's own branch IDs (docs/plans/yellowback-testnet-shadow-fork-plan.md):
# testnet-yb-slow and testnet-legacy sign under these after their split from mainnet. A signer reads
# the one to use from the node (signing_branch_id), never from these constants. SHADOW_BRANCH_ID is
# also NetworkUpgradeInfo's entry for UPGRADE_SHADOW, so nuparams(SHADOW_BRANCH_ID, h) on regtest.
SHADOW_BRANCH_ID = 0x57A24D5D          # testnet-yb-slow, UPGRADE_SHADOW
SLOW_VAULT_BRANCH_ID = 0xE1F1CC08      # testnet-yb-slow, UPGRADE_VAULT
LEGACY_SHADOW_BRANCH_ID = 0x35706728   # testnet-legacy, UPGRADE_SHADOW
SLOW_PQREADY_BRANCH_ID = 0xCA64035F    # testnet-yb-slow, UPGRADE_PQREADY

# The maximum number of nodes a single test can spawn
MAX_NODES = 8
# Don't assign rpc or p2p ports lower than this
PORT_MIN = 11000
# The number of ports to "reserve" for p2p and rpc, each
PORT_RANGE = 5000


class PortSeed:
    # Must be initialized with a unique integer for each process
    n = None

def enable_coverage(dirname):
    """Maintain a log of which RPC calls are made during testing."""
    global COVERAGE_DIR
    COVERAGE_DIR = dirname


def get_rpc_proxy(url, node_number, timeout=None):
    """
    Args:
        url (str): URL of the RPC server to call
        node_number (int): the node number (or id) that this calls to

    Kwargs:
        timeout (int): HTTP timeout in seconds

    Returns:
        AuthServiceProxy. convenience object for making RPC calls.

    """
    proxy_kwargs = {}
    if timeout is not None:
        proxy_kwargs['timeout'] = timeout

    proxy = AuthServiceProxy(url, **proxy_kwargs)
    proxy.url = url  # store URL on proxy for info

    coverage_logfile = coverage.get_filename(
        COVERAGE_DIR, node_number) if COVERAGE_DIR else None

    return coverage.AuthServiceProxyWrapper(proxy, coverage_logfile)


def p2p_port(n):
    assert(n <= MAX_NODES)
    return PORT_MIN + n + (MAX_NODES * PortSeed.n) % (PORT_RANGE - 1 - MAX_NODES)

def rpc_port(n):
    return PORT_MIN + PORT_RANGE + n + (MAX_NODES * PortSeed.n) % (PORT_RANGE - 1 - MAX_NODES)

def check_json_precision():
    """Make sure json library being used does not lose precision converting BTC values"""
    n = Decimal("20000000.00000003")
    satoshis = int(json.loads(json.dumps(float(n)))*1.0e8)
    if satoshis != 2000000000000003:
        raise RuntimeError("JSON encode/decode loses precision")

def bytes_to_hex_str(byte_str):
    return hexlify(byte_str).decode('ascii')

def hex_str_to_bytes(hex_str):
    return unhexlify(hex_str.encode('ascii'))

def str_to_b64str(string):
    return b64encode(string.encode('utf-8')).decode('ascii')

def sync_blocks(rpc_connections, wait=0.125, timeout=60, allow_different_tips=False):
    """
    Wait until everybody has the same tip, and has notified
    all internal listeners of them.

    If allow_different_tips is True, waits until everyone has
    the same block count.
    """
    while timeout > 0:
        if allow_different_tips:
            tips = [ x.getblockcount() for x in rpc_connections ]
        else:
            tips = [ x.getbestblockhash() for x in rpc_connections ]
        if tips == [ tips[0] ]*len(tips):
            break
        time.sleep(wait)
        timeout -= wait

    # Now that the block counts are in sync, wait for the internal
    # notifications to finish
    while timeout > 0:
        notified = [ x.getblockchaininfo()['fullyNotified'] for x in rpc_connections ]
        if notified == [ True ] * len(notified):
            return True
        time.sleep(wait)
        timeout -= wait

    raise AssertionError("Block sync failed")

def sync_mempools(rpc_connections, wait=0.5, timeout=60):
    """
    Wait until everybody has the same transactions in their memory
    pools, and has notified all internal listeners of them
    """
    while timeout > 0:
        pool = set(rpc_connections[0].getrawmempool())
        num_match = 1
        for i in range(1, len(rpc_connections)):
            if set(rpc_connections[i].getrawmempool()) == pool:
                num_match = num_match+1
        if num_match == len(rpc_connections):
            break
        time.sleep(wait)
        timeout -= wait

    # Now that the mempools are in sync, wait for the internal
    # notifications to finish
    while timeout > 0:
        notified = [ x.getmempoolinfo()['fullyNotified'] for x in rpc_connections ]
        if notified == [ True ] * len(notified):
            return True
        time.sleep(wait)
        timeout -= wait

    raise AssertionError("Mempool sync failed")

bitcoind_processes = {}

def initialize_datadir(dirname, n):
    datadir = os.path.join(dirname, "node"+str(n))
    if not os.path.isdir(datadir):
        os.makedirs(datadir)
    rpc_u, rpc_p = rpc_auth_pair(n)
    with open(os.path.join(datadir, "ycash.conf"), 'w', encoding='utf8') as f:
        f.write("regtest=1\n")
        f.write("showmetrics=0\n")
        f.write("rpcuser=" + rpc_u + "\n")
        f.write("rpcpassword=" + rpc_p + "\n")
        f.write("port="+str(p2p_port(n))+"\n")
        f.write("rpcport="+str(rpc_port(n))+"\n")
        f.write("listenonion=0\n")
    return datadir

def rpc_auth_pair(n):
    return 'rpcuser💻' + str(n), 'rpcpass🔑' + str(n)

def rpc_url(i, rpchost=None):
    rpc_u, rpc_p = rpc_auth_pair(i)
    host = '127.0.0.1'
    port = rpc_port(i)
    if rpchost:
        parts = rpchost.split(':')
        if len(parts) == 2:
            host, port = parts
        else:
            host = rpchost
    return "http://%s:%s@%s:%d" % (rpc_u, rpc_p, host, int(port))

def wait_for_bitcoind_start(process, url, i):
    '''
    Wait for bitcoind to start. This means that RPC is accessible and fully initialized.
    Raise an exception if bitcoind exits during initialization.
    '''
    while True:
        if process.poll() is not None:
            raise Exception('bitcoind exited with status %i during initialization' % process.returncode)
        try:
            rpc = get_rpc_proxy(url, i)
            rpc.getblockcount()
            break # break out of loop on success
        except IOError as e:
            if e.errno != errno.ECONNREFUSED: # Port not yet open?
                raise # unknown IO error
        except JSONRPCException as e: # Initialization phase
            if e.error['code'] != -28: # RPC in warmup?
                raise # unknown JSON RPC exception
        time.sleep(0.25)

def initialize_chain(test_dir, num_nodes, cachedir):
    """
    Create a cache of a 200-block-long chain (with wallet) for MAX_NODES
    Afterward, create num_nodes copies from the cache
    """

    # Due to the consensus change fix for the timejacking attack, we need to
    # ensure that the cache is pretty fresh. Specifically, we need the median
    # time past of the chain tip of the cache to be no more than 90 minutes
    # behind the current local time, or else mined blocks will be rejected by
    # all nodes, halting the test. With Sapling active by default, this requires
    # the chain tip itself to be no more than 75 minutes behind the current
    # local time.
    #
    # We address this here, by regenerating the cache if it is more than 60
    # minutes old. This gives 15 minutes of slack initially that an RPC test has
    # to complete in, if it is started right at the oldest cache time. Within an
    # individual test, the first five calls to `generate` will each advance the
    # median time past of the chain tip by 2.5 minutes (with Sapling active by
    # default). Therefore, if the logic between the completion of any two
    # adjacent calls to `generate` within a test takes longer than 2.5 minutes,
    # the excess will subtract from the slack.
    if os.path.isdir(os.path.join(cachedir, "node0")):
        if os.stat(cachedir).st_mtime + (60 * 60) < time.time():
            print("initialize_chain(): Removing stale cache")
            shutil.rmtree(cachedir)

    assert num_nodes <= MAX_NODES
    create_cache = False
    for i in range(MAX_NODES):
        if not os.path.isdir(os.path.join(cachedir, 'node'+str(i))):
            create_cache = True
            break

    if create_cache:

        #find and delete old cache directories if any exist
        for i in range(MAX_NODES):
            if os.path.isdir(os.path.join(cachedir,"node"+str(i))):
                shutil.rmtree(os.path.join(cachedir,"node"+str(i)))

        # Create cache directories, run bitcoinds:
        for i in range(MAX_NODES):
            datadir=initialize_datadir(cachedir, i)
            args = [ os.getenv("BITCOIND", "bitcoind"), "-keypool=1", "-datadir="+datadir, "-discover=0" ]
            args.extend([
                '-nuparams=5ba81b19:1', # Overwinter
                '-nuparams=76b809bb:1', # Sapling
            ])
            if i > 0:
                args.append("-connect=127.0.0.1:"+str(p2p_port(0)))
            bitcoind_processes[i] = subprocess.Popen(args)
            if os.getenv("PYTHON_DEBUG", ""):
                print("initialize_chain: bitcoind started, waiting for RPC to come up")
            wait_for_bitcoind_start(bitcoind_processes[i], rpc_url(i), i)
            if os.getenv("PYTHON_DEBUG", ""):
                print("initialize_chain: RPC successfully started")

        rpcs = []
        for i in range(MAX_NODES):
            try:
                rpcs.append(get_rpc_proxy(rpc_url(i), i))
            except:
                sys.stderr.write("Error connecting to "+rpc_url(i)+"\n")
                sys.exit(1)

        # Create a 200-block-long chain; each of the 4 first nodes
        # gets 25 mature blocks and 25 immature.
        # Note: To preserve compatibility with older versions of
        # initialize_chain, only 4 nodes will generate coins.
        #
        # Blocks are created with timestamps 2.5 minutes apart (matching the
        # chain defaulting above to Sapling active), starting 200 * 2.5 minutes
        # before the current time.
        block_time = int(time.time()) - (200 * PRE_BLOSSOM_BLOCK_TARGET_SPACING)
        for i in range(2):
            for peer in range(4):
                for j in range(25):
                    set_node_times(rpcs, block_time)
                    rpcs[peer].generate(1)
                    block_time += PRE_BLOSSOM_BLOCK_TARGET_SPACING
                # Must sync before next peer starts generating blocks
                sync_blocks(rpcs)
        # Check that local time isn't going backwards
        assert_greater_than(time.time() + 1, block_time)

        # Shut them down, and clean up cache directories:
        stop_nodes(rpcs)
        wait_bitcoinds()
        for i in range(MAX_NODES):
            os.remove(log_filename(cachedir, i, "debug.log"))
            os.remove(log_filename(cachedir, i, "db.log"))
            os.remove(log_filename(cachedir, i, "peers.dat"))
            os.remove(log_filename(cachedir, i, "fee_estimates.dat"))

    for i in range(num_nodes):
        from_dir = os.path.join(cachedir, "node"+str(i))
        to_dir = os.path.join(test_dir,  "node"+str(i))
        shutil.copytree(from_dir, to_dir)
        initialize_datadir(test_dir, i) # Overwrite port/rpcport in zcash.conf

def initialize_chain_clean(test_dir, num_nodes):
    """
    Create an empty blockchain and num_nodes wallets.
    Useful if a test case wants complete control over initialization.
    """
    for i in range(num_nodes):
        initialize_datadir(test_dir, i)


def _rpchost_to_args(rpchost):
    '''Convert optional IP:port spec to rpcconnect/rpcport args'''
    if rpchost is None:
        return []

    match = re.match(r'(\[[0-9a-fA-F:]+\]|[^:]+)(?::([0-9]+))?$', rpchost)
    if not match:
        raise ValueError('Invalid RPC host spec ' + rpchost)

    rpcconnect = match.group(1)
    rpcport = match.group(2)

    if rpcconnect.startswith('['): # remove IPv6 [...] wrapping
        rpcconnect = rpcconnect[1:-1]

    rv = ['-rpcconnect=' + rpcconnect]
    if rpcport:
        rv += ['-rpcport=' + rpcport]
    return rv

def start_node(i, dirname, extra_args=None, rpchost=None, timewait=None, binary=None, stderr=None):
    """
    Start a bitcoind and return RPC connection to it
    """
    datadir = os.path.join(dirname, "node"+str(i))
    if binary is None:
        binary = os.getenv("BITCOIND", "bitcoind")
    args = [ binary, "-datadir="+datadir, "-keypool=1", "-discover=0", "-rest" ]
    args.extend([
        '-nuparams=5ba81b19:1', # Overwinter
        '-nuparams=76b809bb:1', # Sapling
    ])
    if extra_args is not None: args.extend(extra_args)
    bitcoind_processes[i] = subprocess.Popen(args, stderr=stderr)
    if os.getenv("PYTHON_DEBUG", ""):
        print("start_node: bitcoind started, waiting for RPC to come up")
    url = rpc_url(i, rpchost)
    wait_for_bitcoind_start(bitcoind_processes[i], url, i)
    if os.getenv("PYTHON_DEBUG", ""):
        print("start_node: RPC successfully started")
    proxy = get_rpc_proxy(url, i, timeout=timewait)

    if COVERAGE_DIR:
        coverage.write_all_rpc_commands(COVERAGE_DIR, proxy)

    return proxy

def assert_start_raises_init_error(i, dirname, extra_args=None, expected_msg=None):
    with tempfile.SpooledTemporaryFile(max_size=2**16) as log_stderr:
        try:
            node = start_node(i, dirname, extra_args, stderr=log_stderr)
            stop_node(node, i)
        except Exception as e:
            assert 'bitcoind exited' in str(e) #node must have shutdown
            if expected_msg is not None:
                log_stderr.seek(0)
                stderr = log_stderr.read().decode('utf-8')
                if expected_msg not in stderr:
                    raise AssertionError("Expected error \"" + expected_msg + "\" not found in:\n" + stderr)
        else:
            if expected_msg is None:
                assert_msg = "bitcoind should have exited with an error"
            else:
                assert_msg = "bitcoind should have exited with expected error " + expected_msg
            raise AssertionError(assert_msg)

def start_nodes(num_nodes, dirname, extra_args=None, rpchost=None, binary=None):
    """
    Start multiple bitcoinds, return RPC connections to them
    """
    if extra_args is None: extra_args = [ None for _ in range(num_nodes) ]
    if binary is None: binary = [ None for _ in range(num_nodes) ]
    rpcs = []
    try:
        for i in range(num_nodes):
            rpcs.append(start_node(i, dirname, extra_args[i], rpchost, binary=binary[i]))
    except: # If one node failed to start, stop the others
        stop_nodes(rpcs)
        raise
    return rpcs

def log_filename(dirname, n_node, logname):
    return os.path.join(dirname, "node"+str(n_node), "regtest", logname)

def check_node(i):
    bitcoind_processes[i].poll()
    return bitcoind_processes[i].returncode

def stop_node(node, i):
    try:
        node.stop()
    except http.client.CannotSendRequest as e:
        print("WARN: Unable to stop node: " + repr(e))
    bitcoind_processes[i].wait()
    del bitcoind_processes[i]

def stop_nodes(nodes):
    for node in nodes:
        try:
            node.stop()
        except http.client.CannotSendRequest as e:
            print("WARN: Unable to stop node: " + repr(e))
    del nodes[:] # Emptying array closes connections as a side effect

def set_node_times(nodes, t):
    for node in nodes:
        node.setmocktime(t)

def wait_bitcoinds():
    # Wait for all bitcoinds to cleanly exit
    for bitcoind in list(bitcoind_processes.values()):
        bitcoind.wait()
    bitcoind_processes.clear()

def connect_nodes(from_connection, node_num):
    ip_port = "127.0.0.1:"+str(p2p_port(node_num))
    from_connection.addnode(ip_port, "onetry")
    # poll until version handshake complete to avoid race conditions
    # with transaction relaying
    while any(peer['version'] == 0 for peer in from_connection.getpeerinfo()):
        time.sleep(0.1)

def connect_nodes_bi(nodes, a, b):
    connect_nodes(nodes[a], b)
    connect_nodes(nodes[b], a)

def find_output(node, txid, amount):
    """
    Return index to output of txid with value amount
    Raises exception if there is none.
    """
    txdata = node.getrawtransaction(txid, 1)
    for i in range(len(txdata["vout"])):
        if txdata["vout"][i]["value"] == amount:
            return i
    raise RuntimeError("find_output txid %s : %s not found"%(txid,str(amount)))


def gather_inputs(from_node, amount_needed, confirmations_required=1):
    """
    Return a random set of unspent txouts that are enough to pay amount_needed
    """
    assert(confirmations_required >=0)
    utxo = from_node.listunspent(confirmations_required)
    random.shuffle(utxo)
    inputs = []
    total_in = Decimal("0.00000000")
    while total_in < amount_needed and len(utxo) > 0:
        t = utxo.pop()
        total_in += t["amount"]
        inputs.append({ "txid" : t["txid"], "vout" : t["vout"], "address" : t["address"] } )
    if total_in < amount_needed:
        raise RuntimeError("Insufficient funds: need %d, have %d"%(amount_needed, total_in))
    return (total_in, inputs)

def make_change(from_node, amount_in, amount_out, fee):
    """
    Create change output(s), return them
    """
    outputs = {}
    amount = amount_out+fee
    change = amount_in - amount
    if change > amount*2:
        # Create an extra change output to break up big inputs
        change_address = from_node.getnewaddress()
        # Split change in two, being careful of rounding:
        outputs[change_address] = Decimal(change/2).quantize(Decimal('0.00000001'), rounding=ROUND_DOWN)
        change = amount_in - amount - outputs[change_address]
    if change > 0:
        outputs[from_node.getnewaddress()] = change
    return outputs

def send_zeropri_transaction(from_node, to_node, amount, fee):
    """
    Create&broadcast a zero-priority transaction.
    Returns (txid, hex-encoded-txdata)
    Ensures transaction is zero-priority by first creating a send-to-self,
    then using its output
    """

    # Create a send-to-self with confirmed inputs:
    self_address = from_node.getnewaddress()
    (total_in, inputs) = gather_inputs(from_node, amount+fee*2)
    outputs = make_change(from_node, total_in, amount+fee, fee)
    outputs[self_address] = float(amount+fee)

    self_rawtx = from_node.createrawtransaction(inputs, outputs)
    self_signresult = from_node.signrawtransaction(self_rawtx)
    self_txid = from_node.sendrawtransaction(self_signresult["hex"], True)

    vout = find_output(from_node, self_txid, amount+fee)
    # Now immediately spend the output to create a 1-input, 1-output
    # zero-priority transaction:
    inputs = [ { "txid" : self_txid, "vout" : vout } ]
    outputs = { to_node.getnewaddress() : float(amount) }

    rawtx = from_node.createrawtransaction(inputs, outputs)
    signresult = from_node.signrawtransaction(rawtx)
    txid = from_node.sendrawtransaction(signresult["hex"], True)

    return (txid, signresult["hex"])

def random_zeropri_transaction(nodes, amount, min_fee, fee_increment, fee_variants):
    """
    Create a random zero-priority transaction.
    Returns (txid, hex-encoded-transaction-data, fee)
    """
    from_node = random.choice(nodes)
    to_node = random.choice(nodes)
    fee = min_fee + fee_increment*random.randint(0,fee_variants)
    (txid, txhex) = send_zeropri_transaction(from_node, to_node, amount, fee)
    return (txid, txhex, fee)

def random_transaction(nodes, amount, min_fee, fee_increment, fee_variants):
    """
    Create a random transaction.
    Returns (txid, hex-encoded-transaction-data, fee)
    """
    from_node = random.choice(nodes)
    to_node = random.choice(nodes)
    fee = min_fee + fee_increment*random.randint(0,fee_variants)

    (total_in, inputs) = gather_inputs(from_node, amount+fee)
    outputs = make_change(from_node, total_in, amount, fee)
    outputs[to_node.getnewaddress()] = float(amount)

    rawtx = from_node.createrawtransaction(inputs, outputs)
    signresult = from_node.signrawtransaction(rawtx)
    txid = from_node.sendrawtransaction(signresult["hex"], True)

    return (txid, signresult["hex"], fee)

def assert_equal(expected, actual, message=""):
    if expected != actual:
        if message:
            message = "; %s" % message 
        raise AssertionError("(left == right)%s\n  left: <%s>\n right: <%s>" % (message, str(expected), str(actual)))

def assert_true(condition, message = ""):
    if not condition:
        raise AssertionError(message)
        
def assert_false(condition, message = ""):
    assert_true(not condition, message)

def assert_greater_than(thing1, thing2):
    if thing1 <= thing2:
        raise AssertionError("%s <= %s"%(str(thing1),str(thing2)))

def assert_raises(exc, fun, *args, **kwds):
    assert_raises_message(exc, None, fun, *args, **kwds)

def assert_raises_message(ExceptionType, errstr, func, *args, **kwargs):
    """
    Asserts that func throws and that the exception contains 'errstr'
    in its message.
    """
    try:
        func(*args, **kwargs)
    except ExceptionType as e:
        if errstr is not None and errstr not in str(e):
            raise AssertionError("Invalid exception string: Couldn't find %r in %r" % (
                errstr, str(e)))
    except Exception as e:
        raise AssertionError("Unexpected exception raised: " + type(e).__name__)
    else:
        raise AssertionError("No exception raised")

def fail(message=""):
    raise AssertionError(message)


# Returns an async operation result
def wait_and_assert_operationid_status_result(node, myopid, in_status='success', in_errormsg=None, timeout=300):
    print('waiting for async operation {}'.format(myopid))
    result = None
    for _ in range(1, timeout):
        results = node.z_getoperationresult([myopid])
        if len(results) > 0:
            result = results[0]
            break
        time.sleep(1)

    assert_true(result is not None, "timeout occurred")
    status = result['status']

    debug = os.getenv("PYTHON_DEBUG", "")
    if debug:
        print('...returned status: {}'.format(status))

    errormsg = None
    if status == "failed":
        errormsg = result['error']['message']
        if debug:
            print('...returned error: {}'.format(errormsg))
        assert_equal(in_errormsg, errormsg)

    assert_equal(in_status, status, "Operation returned mismatched status. Error Message: {}".format(errormsg))

    return result


# Returns txid if operation was a success or None
def wait_and_assert_operationid_status(node, myopid, in_status='success', in_errormsg=None, timeout=300):
    result = wait_and_assert_operationid_status_result(node, myopid, in_status, in_errormsg, timeout)
    if result['status'] == "success":
        return result['result']['txid']
    else:
        return None

# Line helpers for functional scripts kept byte-identical on both C++ node lines (beta2; first user
# wallet_balance_by_type.py). ycash6's util.py defines the same names for 6.x: SEED_RESTORE_OPTION = '-mnemonicfile'
# (z_exportwallet's recovery phrase), z_sendmany_wait passes no fee (the wallet's ZIP-317 fee) and the privacy policy
# AllowFullyTransparent, and assert_listaddresses_pq checks 6.x's listaddresses.
SEED_RESTORE_OPTION = '-hdseedfile'     # v4.5.0: a new wallet from the HD seed z_exportwallet writes

def z_sendmany_wait(node, fromaddr, amounts, minconf=1):
    """z_sendmany and wait for success; returns the txid (read the fee from gettransaction). v4.5.0: an explicit fee
    of 0.0001 and no privacy policy (the line has none)."""
    opid = node.z_sendmany(fromaddr, amounts, minconf, Decimal('0.0001'))
    return wait_and_assert_operationid_status(node, opid)

def assert_listaddresses_pq(node, expected, exact=('mnemonic_seed',)):
    """6.x: listaddresses lists each post-quantum address of ``expected`` once, in the "pq" array of its source.
    ycash-dd has no listaddresses: this version returns at once."""
    return

# Find a coinbase address on the node, filtering by the number of UTXOs it has.
# If no filter is provided, returns the coinbase address on the node containing
# the greatest number of spendable UTXOs.
# The default cached chain has one address per coinbase output.
def get_coinbase_address(node, expected_utxos=None):
    addrs = [utxo['address'] for utxo in node.listunspent() if utxo['generated']]
    assert(len(set(addrs)) > 0)

    if expected_utxos is None:
        addrs = [(addrs.count(a), a) for a in set(addrs)]
        return sorted(addrs, reverse=True)[0][1]

    addrs = [a for a in set(addrs) if addrs.count(a) == expected_utxos]
    assert(len(addrs) > 0)
    return addrs[0]

def check_node_log(self, node_number, line_to_check, stop_node = True):
    print("Checking node " + str(node_number) + " logs")
    if stop_node:
        self.nodes[node_number].stop()
        bitcoind_processes[node_number].wait()
    logpath = self.options.tmpdir + "/node" + str(node_number) + "/regtest/debug.log"
    with open(logpath, "r", encoding="utf8") as myfile:
        logdata = myfile.readlines()
    for (n, logline) in enumerate(logdata):
        if line_to_check in logline:
            return n
    raise AssertionError(repr(line_to_check) + " not found")

def nuparams(branch_id, height):
    return '-nuparams=%x:%d' % (branch_id, height)

def signing_branch_id(node):
    """The consensus branch id a transaction signed now must commit to: the epoch of the next
    block on ``node``'s tip (``getblockchaininfo``'s ``consensus.nextblock``), so a Python
    signer picks VAULT_BRANCH_ID from the activation height on, and the previous epoch's id
    before it."""
    return int(node.getblockchaininfo()['consensus']['nextblock'], 16)

# Line constants of the scripts shared byte-identical with ycash6 (vault_lock_from.py, wallet_pq_fee_cap.py,
# wallet_yed_ecc_token.py). ycash6's util.py defines the same names for 6.x: its shielding z_sendmany takes the
# -feepolicy fee (None), its Sapling builder pads a lone output to two, and its refusals read "Insufficient funds: have
# 0.00, need", "is greater than the maximum fee allowed by this instance" (refused before building) and
# "SendTransaction: Transaction commit failed:: tx-expiring-soon".
SHIELDING_SEND_FEE = Decimal('0.0001')   # the explicit fee of a shielding z_sendmany
ONE_NOTE_SAPLING_OUTPUTS = 1             # Sapling outputs of a bundle with one real output (no padding on v4.5.0)
STOCK_FEE_OVER_MAXTXFEE = 'CommitTransaction failed'   # an ECC z_sendmany fee above -maxtxfee: the commit is refused
PQ_EXPIRING_COMMIT_REFUSAL = 'SendTransaction: CommitTransaction failed'   # the operation error when the mempool refuses a commit as expiring soon
EMPTY_ECC_SOURCE_REFUSAL = 'Insufficient transparent funds, no UTXOs found for taddr from address.'   # z_sendmany from an ECC address with no coin

def tarfile_extractall(tgz, path):
    """Extract the archive ``tgz`` under ``path`` without letting a member escape it.

    Python 3.11.4+ (and the 3.8-3.10 security backports) have tarfile's ``data`` filter, which
    refuses absolute names, ``..``, links that point outside ``path`` and device files. On an
    interpreter without it, the same rules are checked here before anything is written."""
    if hasattr(tarfile, 'data_filter'):
        tgz.extractall(path=path, filter='data')
        return
    root = os.path.realpath(path)

    def inside(name):
        target = os.path.realpath(os.path.join(root, name))
        return target == root or target.startswith(root + os.sep)

    members = tgz.getmembers()
    for m in members:
        if os.path.isabs(m.name) or not inside(m.name):
            raise ValueError("tar member %r escapes %s" % (m.name, path))
        if not (m.isfile() or m.isdir() or m.issym() or m.islnk()):
            raise ValueError("tar member %r is not a file, directory or link" % m.name)
        if m.issym() and (os.path.isabs(m.linkname) or
                          not inside(os.path.join(os.path.dirname(m.name), m.linkname))):
            raise ValueError("tar symlink %r -> %r escapes %s" % (m.name, m.linkname, path))
        if m.islnk() and (os.path.isabs(m.linkname) or not inside(m.linkname)):
            raise ValueError("tar hard link %r -> %r escapes %s" % (m.name, m.linkname, path))
    tgz.extractall(path=path, members=members)


def seed_restored_balance_ecc(settled):
    """getwalletinfo's balance_ecc of a wallet restored from its seed alone (wallet_balance_by_type.py), given the
    original wallet's view ``settled``. A line difference: ycash-dd's ECC keys are random keypool keys, not derived
    from the seed, so the restore finds no ECC coin: 0, and the getnewaddress key is not the restored wallet's (the
    script expects validateaddress ismine false when this differs from the original's balance_ecc). ycash6 supplies
    its own body: its transparent keys come from the seed and the restore re-finds every ECC coin, so it returns the
    original's balance_ecc there (and ismine true)."""
    return Decimal(0)


# Line helpers for wallet_address_matrix.py, which is byte-identical on both C++ node lines (beta2 D-2, D-6). ycash6's
# util.py defines the same names for 6.x: z_sendmany_opid passes the privacy policy AllowFullyTransparent and a fee of
# None (the wallet's ZIP-317 fee) unless one is given, z_mergetoaddress_call passes NoPrivacy, a lone Sapling output is
# padded to two (2 actions), the coinbase-only refusal reads "coinbase outputs will not be selected", z_mergetoaddress
# takes notes only at nAnchorConfirmations (3) deep, and PRIVACY_POLICY is True.
PRIVACY_POLICY = False                 # v4.5.0: z_sendmany and z_mergetoaddress take no privacy policy (D-5 is 6.x only)
LONE_SAPLING_OUTPUT_ACTIONS = 1        # ZIP-317 logical actions of one Sapling output with no Sapling spend
Z_MERGE_NOTE_DEPTH = 1                 # the depth from which z_mergetoaddress merges a Sapling note
COINBASE_ONLY_TRANSPARENT_REFUSAL = 'Could not find any non-coinbase UTXOs to spend'


def z_sendmany_opid(node, fromaddr, amounts, minconf=1, fee=None):
    """z_sendmany with the documented arguments; returns the operation id. ``amounts`` is [(address, amount)]. A fee
    of None leaves the wallet's default (v4.5.0: DEFAULT_FEE, raised to what a post-quantum input needs)."""
    args = [fromaddr, [{'address': a, 'amount': v} for a, v in amounts], minconf]
    if fee is not None:
        args.append(fee)
    return node.z_sendmany(*args)


def z_mergetoaddress_call(node, fromaddrs, toaddr, fee=None, limit=None):
    """z_mergetoaddress with the documented arguments (v4.5.0: no privacy policy); returns the RPC's result."""
    assert fee is not None or limit is None, 'v4.5.0 takes the limit only after an explicit fee'
    args = [fromaddrs, toaddr]
    if fee is not None:
        args.append(fee)
    if limit is not None:
        args.append(limit)
    return node.z_mergetoaddress(*args)

def lockunspent_true(node):
    """`lockunspent true`: unlock every locked coin (the Yellowback layer re-applies its own locks). v4.5.0 takes the
    single argument; ycash6's body unlocks each listed outpoint itself (its argument table needs both arguments and it
    refuses an overlay outpoint, yed-locked-outpoint)."""
    assert node.lockunspent(True)
