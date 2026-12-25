# IN-4b: ycash-dd hooks for addresses, the address index, value pools and relay policy

- Code: `b7/in-hooks-policy` at `df8ce07cf8ea5ca3e8e0471ba2f52956bf63c9b5`, ten commits on `upgrade/pqready` `5554fc191`. Source: ycash6 `f325d2580` (IN-2b).
- **It compiles** on this line, in the cloud, with no tracked file changed (node, `test_bitcoin`, `test_pq_hooks`, `ycash-gtest`).
- **The tests ran in a build with one local change**: no Sprout parameter file (see Build, 5). It is in no pushed commit.
- No switch is flipped: `PQMultisigFormsBuilt()` and `pq::BonsaiBuilt()` are false.

## Build (this line's cloud build works)

Container: Ubuntu 24.04, 4 cores, 15 GB, clang 18.1.8 and Rust 1.63.0 from depends. No tracked file is changed.

1. `apt-get install -y` the package list of the task.
2. `libtinfo.so.5`: depends takes it from ftp.debian.org (refused), and clang 18.1.8 needs it (a link to
   `libtinfo.so.6` fails: `version NCURSES_TINFO_5.0.19991023 not found`). Installed from Ubuntu's signed jammy
   archive with a temporary source list:
   `deb [signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] http://archive.ubuntu.com/ubuntu jammy main universe`
   (and `jammy-updates`), `apt-get update && apt-get install -y --no-install-recommends libtinfo5`, then the list removed.
3. `BUILD_STAGE=depends ./zcutil/build.sh -j4` with these make variables, and the same ones again for `./zcutil/build.sh -j4`:

```
"native_packages=native_clang native_ccache native_rust native_b2"
"native_clang_dependencies="
"boost_download_path=https://downloads.sourceforge.net/project/boost/boost/1.83.0"
"libsodium_download_path=https://github.com/jedisct1/libsodium/releases/download/1.0.18-RELEASE"
```

   The first two leave out `native_libtinfo5` (a command-line `native_packages` replaces the `+=` lines, so
   `native_b2` must be named). The other packages (bdb, googletest, libevent, zeromq, utfcpp, ccache, clang, Rust)
   download from their own URLs. All sha256 checks stay on.
4. Slow step: `cargo vendor` of Rust 1.63 reads the whole git index of crates.io (about 2.5 minutes). A newer cargo does it in
   4 seconds from the same `Cargo.lock`: `cargo vendor --locked ... vendored-sources`, packed as
   `depends/sources/vendored-crates.tar.gz`, which `depends/Makefile` takes when it exists (tried beside the build, not
   used for the results below).
5. Parameters: `sapling-spend.params` and `sapling-output.params` joined from the crates
   `wagyu-zcash-parameters-{1..6}` 0.2.0 (static.crates.io); both have the sha256 of `zcutil/fetch-params.sh`.
   `sprout-groth16.params` is on no reachable host. This line's node, `test_bitcoin` and `zcash-gtest` do not start
   without it. **So the test binaries were built in a scratch copy with one change in `src/init.cpp`,
   `src/test/test_bitcoin.cpp` and `src/gtest/main.cpp`: a null Sprout path is given to
   `librustzcash_init_zksnark_params` (which accepts one).** Nothing that makes or verifies a JoinSplit can run.
   That change is in no pushed commit; the branch as pushed was compiled unchanged.
6. Python: a venv with `simplejson`, `pyzmq` and the `pyblake2.py` shim.

Timings: depends about 8 minutes (2.5 of them the crates.io index), the whole tree about 12 minutes with `-j4`.

## Missing base

Nothing. `upgrade/pqready` has IN-4a (#262) and, beyond it, the shared-signature rule (#265) and
`OP_CHECKPQMULTISIG` (#266): `policy/pqmultisigpolicy`, `policy/pqsharedpolicy`, `policy/pqfeatures`,
`script/pqmultisig`, `script/pqshared`, the test stubs and the `test_pq_hooks` target.

## Done

| ycash6 commit | Here |
|---|---|
| 7f04bd522 | `8d48ade52` Falcon multisig outside consensus: script type, destination and addresses, not switched on |
| f55061d19 | `7d4e2fc71` Falcon multisig outside consensus: address index type and value pool, not switched on |
| 1179bd58c | `f8da76eeb` Relay policy: the calls for shared signatures and Falcon multisig, not filled |
| 65d148a20 | `167545af4` net: a transaction the mempool would refuse as not yet usable is not announced or sent |
| 47f66f373 | `51f292759` getcoinbasetemplatefor: a multisig address cannot receive a coinbase |
| 9c4733c0e | `2df4d0691` net: the announcement test reads a parent's output without copying its coins |
| ea09e3dde, and the code lines of cef3cd238 and f325d2580 | `eb42b24c8` z_validateaddress: the Falcon multisig address, not switched on |
| none: `src/rpc/client.cpp`, the task of this package | `afb4d5a38` rpc: the argument table of the Falcon multisig calls |
| 9dc1d8d19, f3973a475 and the tests of cef3cd238, f325d2580 | `904c52c6a` Tests of the hooks for addresses, the address index, value pools and relay policy |
| none: the lock order of this line | `df8ce07cf` net: the announcement test takes the pool's lock before the peer's queue |

Missing from the package: nothing known. What did not run is under "Not run".

## Where this line differs from ycash6

| Here | Difference |
|---|---|
| `src/script/script.h:618` | `P2PQMULTISIG = 4` (5 there; this line has no P2PK index type). No `AddressIndexKey` here, so `script.cpp` changes `GetType` and `AddressHash` only |
| `src/script/standard.h:66` | `CPQMultisigID` is in `standard.h`, where this line has `CPQKeyID` (`script.h` there) |
| `src/script/standard.cpp` `MatchPayToPQKeyHash`, `GetScriptForPQKey` | not changed: no scheme 3 arm, not even behind `pq::BonsaiBuilt()` |
| `src/script/script.cpp` `IsPQPKHForIndex`; `src/valuepools.cpp` `ClassifyTransparentScript`, `SchemeName`, `pq_by_scheme` | no scheme 3 arm |
| `src/valuepools.h:65` | `Record.pq3` exists only so that the stored record is ycash6's; nothing here adds to it |
| `src/key_io.cpp:44-56`, `:312` | no `PQBonsaiAddressVersion`; the multisig arm is inside `DecodeDestination`'s base58 branch. The bytes of `sqk`, `tqk`, `rqk` are ycash6's |
| `src/policy/policy.cpp:145`, `PQSpendInputSize` | the output gate asks for multisig only; no Bonsai input size. Dust uses `::minRelayTxFee`, as this line does |
| `src/main.cpp:6481-6493` | `getdata`: one test for a transaction in the pool, and for one that has left it, read back from `mapRelay` (serialized here) |
| `src/main.cpp:7343` | the answer to `mempool` is in `ProcessMessage`, not in `SendMessages` |
| `src/main.cpp:7847-7860`, `:7894` | the send loop of `inv` had no lookup and no expiring-soon test: the held-back ids are looked up in the pool first, from a copy of the queue, and dropped in the loop. An id that is not in the pool is sent as before |
| `src/policy/pqfeatures.cpp:83-96` | the lookup without copies reads the parent under `pool.cs` (`mapTx`): this pool has no `get()` that returns a shared pointer |
| `src/rpc/misc.cpp:338-349` | `z_validateaddress` gives `type: "pqmultisig"`, as this line's other answers; no `address_type` here |
| `src/rpc/client.cpp:226-235` | the argument rows of `pqmultisig_*`; ycash6 has them in `src/rpc/common.h` since IN-2a |
| `src/keystore.cpp`, `src/wallet/rpcwallet.cpp` | not changed: no visitor there on this line. In the wallet the compiler asked for `src/wallet/wallet.cpp:7004` only |
| tests | see Deviations |

## Deviations

- The four test commits of ycash6 are one commit here (`904c52c6a`); its code lines are in the commit of `z_validateaddress`.
- Two commit subjects leave out "and Bonsai", because this line does not get those parts.
- **No Bonsai arm behind a switch.** IN-2b's plan allows scheme 3 in `MatchPayToPQKeyHash` "only if built". Here it is
  never built, and `GetScriptForPQKey` is reached from consensus code, so an arm that can never open was not added.
  The tests hold that the script and the address stay unknown with the Bonsai switch forced on.
- `relay_refusal_with_two_parents` and `relay_refusal_without_copies` use a multisig coin where ycash6 uses a Bonsai
  coin, with the Bonsai switch off: forced on, a feature would wait at every height of this line.
- `held_back_transaction_is_not_announced` sends a real `mempool` message, fills `mapRelay` itself, and has a case
  for a transaction that is in the relay store only.
- New: `multisig_call_arguments` (the rows of `client.cpp`), and the address bytes of all three networks.
- Files outside the plan's list for this package: as in IN-2b (`rpc/mining.cpp`, `rpc/blockchain.cpp`, `main.cpp`,
  `policy/pqfeatures.*`, `policy/pq{multisig,shared}policy.*`, `script/pqmultisig.*`, `Makefile.test.include`).

## Limits

- As IN-2b: setting the switch changes the class and index type of outputs that may already be on a chain. IN-13 owes the
  rule for stores and indexes that exist.
- As IN-2b: a transaction of the relay store whose parent is neither in the pool nor unspent in the tip is judged with an
  empty coin, and a held-back announcement is dropped, not kept.
- Cost while a built feature is not usable (on a network without the heights: always). Per announced id and peer: one
  pool lookup, then per input one pool lookup or one coins-cache lookup. For `getdata` of a transaction that has left the
  pool: one deserialization of the stored bytes, also when every feature is usable. Argued from the code, not measured.
- Lock order: `YellowbackWallet::Commit` relays while it holds `mempool.cs` (`src/yellowback/wallet.cpp:75`, `:130`), so the
  send loop asks the pool before it takes `cs_inventory`. The first version (`167545af4`) had it the other way round;
  `df8ce07cf` corrects it. An id queued between the two is not tested in that pass; it was accepted for the same next block.
- A record with a scheme 3 amount (written by a ycash6 node) would be read here and shown in no `pq_by_scheme` row.
- `mempool` answers and `inv` of a held-back transaction have a unit test, no functional test.

## Results

All on the last code commit, Linux x86_64, in the build without the Sprout parameter file (Build, 5).

- `test_pq_hooks`: 30 of 30 cases (14 of IN-4a, 16 new). `pq_forms_tests`: 4 of 4.
- `test_bitcoin`: **1047 of 1051 cases pass in one run**, 55,536,385 assertions. The other 4 were left out: they need
  `sprout-groth16.params` (`rpc_wallet_tests/rpc_z_sendmany_internals`, `rpc_z_shieldcoinbase_internals`,
  `rpc_z_mergetoaddress_internals`, `transaction_tests/test_basic_joinsplit_verification`).
  `rpc_z_mergetoaddress_parameters` fails when it runs alone, here and on the parent commit alike: it needs an earlier
  case to have ended the initial-download state.
- `ycash-gtest`: 251 pass; left out for the same reason: `Joinsplit.FullApiTest`, `TransactionBuilder.SaplingToSprout`,
  `TransactionBuilder.SproutToSproutAndSapling`.
- Functional, 11 scripts pass: `getrawtransaction_insight_pq`, `value_pools_by_type`, `getcoinbasetemplatefor`, `wallet_pq_address`, `pq_shared_blocks`, `pq_features_peer_minimum`, `vault_pq_relay`, `decodescript`, `wallet_address_matrix`, `mempool_reorg`, `wallet_pq_coinbase_spend`.
- The same five empty stubs of IN-4a pass and test nothing: `pq_shared_relay`, `pq_multisig_policy`,
  `pq_multisig_wallet`, `signrawtransaction_pq_shared`, `pq_index_forms`.
- `qa/yellowback-audit.sh` with ycash6 `f325d2580` as the other line: exit 0, 19 PASS, no FAIL. That includes
  `qa/yellowback-cross-line.py`, the trees check and the parameter comparison ("identical on both lines", apart from
  `pq_bonsai_height` and `sapling_no_deposit_height`, which only ycash6 has).
- `test_yellowback_cross_line.py` 7, `test_yellowback_rpcversion.py` 6, `test_yellowback_vault_params.py` 22,
  `test_yellowback_release_heights.py` 24: all pass.
- **No behaviour change, two nodes.** The parent's binary and this one, not connected, given the same transactions and
  blocks: a transaction with multisig-shaped, OP_3, Falcon and P2SH outputs (the P2SH script holds an unexecuted
  0xc3) and six spends of them. Same verdict and text for each; same `validateaddress`, `z_validateaddress`,
  `decodescript`, `getrawtransaction`, `gettxout`, `getspentinfo`, `gettxoutsetinfo`, `getblockchaininfo`,
  `getcoinbasetemplatefor`, the five address index calls, and `getblock` and `getblockdeltas` of every block.
  Left out of the comparison: `time`, `mempooltime`, `size_on_disk`, `build`, `errors`, `sigops`, `longpollid`, `curtime` at the top level.
  Run with `-pqbonsaiheight=111` (363 answers) and with `-pqfeaturesuseheight=130` (295 answers; three of the spends get
  `pq-multisig-not-yet` on both).
- **Stored bytes.** In the first run each binary then opened the other's data directory without a reindex, gave the same
  pools and index rows, mined on, and the directories were swapped back once more.
- `-pqbonsaiheight=111`: a scheme 3 spend at height 114 is REJECTED ("scheme unknown or not active"). REJECTED too: an
  `rqb` and an `rqk` address.
- Lock order: a build with `--enable-debug` and `DEBUG_LOCKORDER_LOGONLY`, as the pull-request tier makes it; `wallet_pq_sendmany_lock`, `wallet_pq_fee_cap`, `wallet_yed_ecc_token`, `wallet_balance_by_type`, `wallet_spent_notify_lag`, `vault_primitive`, `yellowback_index` pass, and `qa/yellowback-lockorder-check.py` finds 0 failing
  reports. No report names `cs_inventory`, `cs_mapRelay` or a lock site of this change.

## Not run

- Each commit alone: the head was compiled and tested, the commits before it were not built one by one.
- The four `test_bitcoin` cases and three gtest cases that need the Sprout parameter file.
- The push tier as a whole (only the functional tests named above), CI, macOS, Windows, the sanitizer build.
- The script fuzz target's corpus on parent and head (common proof c). `src/script/interpreter.*` is unchanged; the
  existing vector files were replayed by `test_bitcoin`.
- Relay policy between two nodes on a network that requires standard transactions: regtest accepts non-standard ones, so
  standardness is shown by the unit tests only.

## Rule, test, fault

Each fault is planted alone: one scratch copy holds all of them and an environment variable selects one at run time. **81 of 81 are caught**; with none selected both suites pass.
Row 70 was first planted without its second half; that form changes no answer (the next test repeats it) and was not caught, so the row removes both.

| # | Fault (alone) | File | Test case | First failing check |
|---|---|---|---|---|
| 1 | Solver does not ask the forms switch | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:157`: `MatchPQMultisig(Multisig(), hash) == ms has failed [true != false]` |
| 2 | Solver asks PQMultisigBuilt instead | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:157`: `MatchPQMultisig(Multisig(), hash) == ms has failed [true != false]` |
| 3 | any scheme number in the multisig script | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:176`: `!MatchPQMultisig(other, hash) has failed` |
| 4 | any opcode in the multisig script | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:176`: `!MatchPQMultisig(other, hash) has failed` |
| 5 | longer multisig script matches | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:176`: `!MatchPQMultisig(other, hash) has failed` |
| 6 | policy hash given as a key id | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:164`: `dest == CTxDestination(CPQMultisigID(FALCON, HASH)) has failed` |
| 7 | a multisig P2SH wrapper has an argument count | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:165`: `ScriptSigArgsExpected(type, sol) == -1 has failed [1 != -1]` |
| 8 | OP_3 accepted as a key script when Bonsai is on | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:179`: `!Solver(PQPKH(BONSAI), type, sol) has failed` |
| 9 | GetScriptForPQKey makes a scheme 3 script | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:182`: `GetScriptForPQKey(CPQKeyID(BONSAI, HASH)).empty() has failed` |
| 10 | GetScriptForPQMultisig takes any scheme | `script/standard.cpp` | `script_type_and_destination` | `pq_hooks_forms_tests:170`: `GetScriptForDestination(CPQMultisigID(scheme, HASH)).empty() has failed` |
| 11 | address does not ask the forms switch | `key_io.cpp` | `addresses` | `pq_hooks_forms_tests:280`: `keyIO.EncodeDestination(CPQMultisigID(FALCON, HASH)) == ms ? rqk : "" has failed [rqk2No6T9zpvqeo...` |
| 12 | wrong regtest address byte | `key_io.cpp` | `addresses` | `pq_hooks_forms_tests:268`: `EncodeBase58Check(k).substr(0, 3) == std::string(prefix) + "k" has failed [rqj != rqk]` |
| 13 | wrong mainnet address byte | `key_io.cpp` | `addresses` | `pq_hooks_forms_tests:268`: `EncodeBase58Check(k).substr(0, 3) == std::string(prefix) + "k" has failed [sqj != sqk]` |
| 14 | an rqb address is decoded | `key_io.cpp` | `addresses` | `pq_hooks_forms_tests:286`: `!IsValidDestination(keyIO.DecodeDestination(rqb)) has failed` |
| 15 | the encoder takes any multisig scheme | `key_io.cpp` | `addresses` | `pq_hooks_forms_tests:282`: `keyIO.EncodeDestination(CPQMultisigID(SLH, HASH)) == "" has failed [rqk2No6T9zpvqeoGNGn34D2tcJZXK...` |
| 16 | index type does not ask the forms switch | `script/script.cpp` | `address_index_type` | `pq_hooks_forms_tests:308`: `Multisig().GetType() == ms ? CScript::P2PQMULTISIG : CScript::UNKNOWN has failed [4 != 0]` |
| 17 | multisig indexed under the key type | `script/script.cpp` | `address_index_type` | `pq_hooks_forms_tests:308`: `Multisig().GetType() == ms ? CScript::P2PQMULTISIG : CScript::UNKNOWN has failed [3 != 4]` |
| 18 | wrong first byte of the index key | `script/script.cpp` | `address_index_type` | `pq_hooks_forms_tests:309`: `Multisig().AddressHash() == (ms ? IndexKey(0x02) : uint160()) has failed` |
| 19 | OP_3 indexed as a key | `script/script.cpp` | `address_index_type` | `pq_hooks_forms_tests:310`: `PQPKH(BONSAI).GetType() == CScript::UNKNOWN has failed [3 != 0]` |
| 20 | multisig stays plain transparent value | `valuepools.cpp` | `value_pool_class` | `pq_hooks_forms_tests:327`: `ClassifyTransparentScript(Multisig()).cls == (ms ? PoolClass::PQ_MULTISIG : PoolClass::TRANSPAREN...` |
| 21 | multisig counted as Falcon keys | `valuepools.cpp` | `value_pool_class` | `pq_hooks_forms_tests:341`: `r.pq2 == 7 has failed [20 != 7]` |
| 22 | OP_3 counted as a key | `valuepools.cpp` | `value_pool_class` | `pq_hooks_forms_tests:329`: `b.cls == PoolClass::TRANSPARENT_ECC has failed` |
| 23 | range test without multisig | `valuepools.cpp` | `value_pool_record_versions` | `pq_forms_tests:248`: `!s.IsSane() has failed` |
| 24 | range test without scheme 3 | `valuepools.cpp` | `value_pool_record_versions` | `pq_forms_tests:245`: `!s.IsSane() has failed` |
| 25 | equality without multisig | `valuepools.cpp` | `value_pool_record_versions` | `pq_forms_tests:216`: `got != r has failed` |
| 26 | equality without scheme 3 | `valuepools.cpp` | `value_pool_record_versions` | `pq_forms_tests:216`: `got != r has failed` |
| 27 | running bound without multisig | `valuepools.cpp` | `value_pool_running_totals_are_bounded` | `pq_hooks_forms_tests:381`: `a total leaves its range (transparent -2099999999999000, pq 0+0+0, multisig -4200000000000000, ch...` |
| 28 | pool pq_multisig shown while not built | `valuepools.cpp` | `rpc_transparent_pools` | `pq_hooks_forms_tests:772`: `ids(find_value(j, "pools"), "id") == expectedPools has failed` |
| 29 | pool pq_multisig shows another amount | `valuepools.cpp` | `rpc_transparent_pools` | `pq_hooks_forms_tests:777`: `zat(find_value(j, "pools"), "id", "pq_multisig") == 500 has failed [30 != 500]` |
| 30 | record always written as version 2 | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:201`: `Hex(r) == v1 has failed [028668010203283206070000 != 01866801020328320607]` |
| 31 | version 2 not chosen for multisig | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:212`: `Hex(n) == v2 has failed [01866801020328320607 != 028668010203283206070009]` |
| 32 | version 2 not chosen for scheme 3 | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:212`: `Hex(n) == v2 has failed [01866801020328320607 != 028668010203283206070800]` |
| 33 | version 2 is not read | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:215`: `Read(v2, got) && got == n has failed` |
| 34 | any version is read | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:232`: `00866801020328320607` |
| 35 | version 1 leaves the new amounts | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:222`: `Read(v1, back) && back == r has failed` |
| 36 | ECC total without multisig | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:239`: `s.TransparentECC() == 1000 - 103 - 200 - 3 - 40 - 50 has failed [804 != 604]` |
| 37 | ECC total without scheme 3 | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:239`: `s.TransparentECC() == 1000 - 103 - 200 - 3 - 40 - 50 has failed [704 != 604]` |
| 38 | post-quantum total without scheme 3 | `valuepools.h` | `value_pool_record_versions` | `pq_forms_tests:238`: `s.TransparentPQ() == 103 has failed [3 != 103]` |
| 39 | multisig output standard before first use | `policy/policy.cpp` | `standard_outputs` | `pq_hooks_forms_tests:412`: `reason(Multisig(), COIN) == "scriptpubkey" has failed [ != scriptpubkey]` |
| 40 | multisig output one block late | `policy/policy.cpp` | `standard_outputs` | `pq_hooks_forms_tests:399`: `reason(Multisig(), COIN) == useHeight <= 101 ? "" : "scriptpubkey" has failed [scriptpubkey != ]` |
| 41 | multisig output with the ordinary dust test | `policy/policy.cpp` | `standard_outputs` | `pq_hooks_forms_tests:424`: `reason(Multisig(), GetPQDustThreshold(out, ::minRelayTxFee) - 1) == "dust" has failed [ != dust]` |
| 42 | dust without the size of the policy file | `policy/policy.cpp` | `standard_outputs` | `pq_hooks_forms_tests:422`: `GetPQDustThreshold(out, CFeeRate(100)) == 2541 has failed [12 != 2541]` |
| 43 | input check does not skip a member | `policy/policy.cpp` | `standard_inputs_and_sigops` | `pq_hooks_forms_tests:494`: `AreInputsStandard(CTransaction(two), view, branch) has failed` |
| 44 | input check skips the leader too | `policy/policy.cpp` | `standard_inputs_and_sigops` | `pq_hooks_forms_tests:497`: `!AreInputsStandard(CTransaction(two), view, branch) has failed` |
| 45 | multisig scriptSig held to the ordinary size | `policy/policy.cpp` | `standard_inputs_and_sigops` | `pq_hooks_forms_tests:473`: `AreInputsStandard(CTransaction(ms), view, branch) == last == 107 has failed [false != true]` |
| 46 | policy file not asked about the input | `policy/policy.cpp` | `standard_inputs_and_sigops` | `pq_hooks_forms_tests:462`: `forced::multisigInputCalls == 1 has failed [0 != 1]` |
| 47 | sigop count of the opcode missing | `policy/policy.cpp` | `standard_inputs_and_sigops` | `pq_hooks_forms_tests:508`: `GetPQSigOpCount(Multisig()) == 320U has failed [0 != 320]` |
| 48 | multisig input counted by the coin script | `policy/policy.cpp` | `standard_inputs_and_sigops` | `pq_hooks_forms_tests:513`: `GetPQSigOpCount(CTransaction(both), view) == 60U + 340U has failed [660 != 400]` |
| 49 | sigop count does not skip a member | `policy/policy.cpp` | `standard_inputs_and_sigops` | `pq_hooks_forms_tests:495`: `GetPQSigOpCount(CTransaction(two), view) == 0U has failed [40 != 0]` |
| 50 | multisig has no key scheme | `policy/policy.cpp` | `standard_outputs` | `pq_hooks_forms_tests:435`: `PQScriptScheme(Multisig(), TX_PQMULTISIG) == std::optional<uint8_t>(FALCON) has failed` |
| 51 | getdata does not ask | `main.cpp` | `held_back_transaction_is_not_announced` | `pq_forms_tests:339`: `2falsetrue tx 2` |
| 52 | getdata does not read the relay store | `main.cpp` | `held_back_transaction_is_not_announced` | `pq_forms_tests:339`: `2truefalse tx 2` |
| 53 | the answer to mempool does not ask | `main.cpp` | `held_back_transaction_is_not_announced` | `pq_forms_tests:310`: `SentInv(asks) == expected has failed` |
| 54 | inv does not ask | `main.cpp` | `held_back_transaction_is_not_announced` | `pq_forms_tests:319`: `SentInv(peer) == expected has failed` |
| 55 | inv asks for the tip, not the next block | `main.cpp` | `held_back_transaction_is_not_announced` | `pq_forms_tests:319`: `SentInv(peer) == expected has failed` |
| 56 | mempool answer asks for the tip | `main.cpp` | `held_back_transaction_is_not_announced` | `pq_forms_tests:310`: `SentInv(asks) == expected has failed` |
| 57 | getdata asks for the tip | `main.cpp` | `held_back_transaction_is_not_announced` | `pq_forms_tests:339`: `1falsetrue tx 1` |
| 58 | lookup reads the chain, not the pool | `policy/pqfeatures.cpp` | `relay_refusal_without_copies` | `pq_hooks_forms_tests:613`: `forced::relaySpent == copiedSpent has failed` |
| 59 | lookup hands on an unspendable output | `policy/pqfeatures.cpp` | `relay_refusal_without_copies` | `pq_hooks_forms_tests:612`: `direct == copied has failed [pq-multisig-not-yet != ]` |
| 60 | lookup gives the coins in another order | `policy/pqfeatures.cpp` | `relay_refusal_without_copies` | `pq_hooks_forms_tests:613`: `forced::relaySpent == copiedSpent has failed` |
| 61 | lookup reads coins when nothing waits | `policy/pqfeatures.cpp` | `relay_refusal_without_copies` | `pq_hooks_forms_tests:613`: `forced::relaySpent == copiedSpent has failed` |
| 62 | validateaddress without the policy object | `rpc/misc.cpp` | `rpc_address_answers` | `pq_hooks_forms_tests:650`: `critical ms.isObject() has failed` |
| 63 | validateaddress without k and n | `rpc/misc.cpp` | `rpc_address_answers` | `pq_hooks_forms_tests:651`: `ms.size() == 3U has failed [1 != 3]` |
| 64 | z_validateaddress refuses a multisig address | `rpc/misc.cpp` | `rpc_address_answers` | `pq_hooks_forms_tests:632`: `find_value(z, "isvalid").get_bool() == on has failed [false != true]` |
| 65 | z_validateaddress gives another type | `rpc/misc.cpp` | `rpc_address_answers` | `pq_hooks_forms_tests:644`: `find_value(z, "type").get_str() == "pqmultisig" has failed [pq != pqmultisig]` |
| 66 | index lookup under the key type | `rpc/misc.cpp` | `rpc_address_index` | `pq_hooks_forms_tests:685`: `"error: Unknown address type"` |
| 67 | index row not named as asked | `rpc/misc.cpp` | `rpc_address_index` | `pq_hooks_forms_tests:685`: `"error: Unknown address type"` |
| 68 | requested multisig name not kept | `rpc/misc.cpp` | `rpc_address_index` | `pq_hooks_forms_tests:685`: `"error: Unknown address type"` |
| 69 | spent-index row of type 4 not resolved | `rpc/rawtransaction.cpp` | `rpc_spent_and_block_deltas` | `pq_hooks_forms_tests:714`: `dest == (on ? CTxDestination(CPQMultisigID(FALCON, HASH)) : CTxDestination(CNoDestination())) has...` |
| 70 | spent-index row type not compared, nor the destination kind | `rpc/rawtransaction.cpp` | `rpc_spent_and_block_deltas` | `pq_hooks_forms_tests:716`: `!IsValidDestination(SpentInfoDestination(COutPoint(parentTx.GetHash(), 1), info, &prevTxs)) has f...` |
| 71 | getblockdeltas without the multisig address | `rpc/blockchain.cpp` | `rpc_spent_and_block_deltas` | `exception`: `std::runtime_error: JSON value is not a string as expected` |
| 72 | coinbase template for a multisig address | `rpc/mining.cpp` | `rpc_coinbase_template_refusal` | `pq_hooks_forms_tests:797`: `Call("getcoinbasetemplatefor", params).getValStr() == on ? "error: a multisig address cannot rece...` |
| 73 | a policy hash that is a key hash is mine | `script/ismine.cpp` | `not_mine_and_not_signed_by_one_key` | `pq_hooks_forms_tests:818`: `IsMine(keystore, multisig) == ISMINE_NO has failed [4 != 0]` |
| 74 | one key signs a multisig output | `script/sign.cpp` | `not_mine_and_not_signed_by_one_key` | `pq_hooks_forms_tests:823`: `one.scriptSig.empty() has failed` |
| 75 | the first partial scriptSig is kept | `script/sign.cpp` | `not_mine_and_not_signed_by_one_key` | `pq_hooks_forms_tests:828`: `CombineSignatures(multisig, checker, shorter, longer, branch).scriptSig == longer.scriptSig has f...` |
| 76 | the forms switch is on | `script/pqmultisig.cpp` | `not_switched_on` | `pq_forms_tests:126`: `!PQMultisigFormsBuilt() has failed` |
| 77 | input shape stub answers true | `policy/pqmultisigpolicy.cpp` | `not_switched_on` | `pq_forms_tests:189`: `!IsStandardPQMultisigInput({}) has failed` |
| 78 | dust stub has a size | `policy/pqmultisigpolicy.cpp` | `not_switched_on` | `pq_forms_tests:188`: `PQMultisigDustInputSize() == 0U has failed [1 != 0]` |
| 79 | sigop stub counts | `policy/pqmultisigpolicy.cpp` | `not_switched_on` | `pq_forms_tests:183`: `GetPQSigOpCount(CTransaction(spend), view) == 40U has failed [60 != 40]` |
| 80 | role stub names members | `policy/pqsharedpolicy.cpp` | `not_switched_on` | `pq_forms_tests:181`: `PQSharedPolicyRoles(CTransaction(spend), view).empty() has failed` |
| 81 | an argument row missing | `rpc/client.cpp` | `multisig_call_arguments` | `pq_forms_tests:261`: `pqmultisig_newtx 2` |

## Pull request text

> # Hooks for addresses, the address index, value pools and relay policy on this line (IN-4b), no behaviour change
>
> Twin of ycash6 #263 (`f325d2580`). Plan: `docs/plans/beta7/sections/00-integration.md`, IN-4b. The places outside
> consensus where Falcon multisig and shared signatures will be visible get their type, their call and their test.
> Nothing is switched on: `PQMultisigFormsBuilt()` is new and false. The node answers as its parent commit does.
> This line never has Bonsai: scheme 3 stays an unknown script and an `rqb` address is refused. The value-pool record is
> ycash6's (version 1 while the new amounts are 0, version 2 otherwise, both read), and so are the bytes of the
> `sqk` / `tqk` / `rqk` address. The index type of multisig is 4 here.
>
> The four-part check, the tests, the limits and the deviations follow (sections of this report).

## Four-part check (changed lines under `src/script/` and in `src/main.cpp`; no rule changes)

**Output type and destination** (`src/script/standard.{h,cpp}`, `src/script/pqmultisig.{h,cpp}`).
- ycash6 names the `20 <policyHash> 52 c3` output `TX_PQMULTISIG` in `src/script/standard.cpp`, with `CPQMultisigID` in
  `src/script/script.h`, using a template matcher in `Solver` behind `PQMultisigFormsBuilt()`; the same matcher file
  accepts scheme 3 where `pq::BonsaiBuilt()`.
- This line has the same `Solver` and `CTxDestination`, but `CPQKeyID` and `CScriptID` live in
  `src/script/standard.h`, and it has no Bonsai.
- So `CPQMultisigID` stands beside `CPQKeyID` in `standard.h`, the multisig matcher is the same, and
  `MatchPayToPQKeyHash` and `GetScriptForPQKey` are not touched.
- No smaller change will do: without a type of its own a policy hash would be taken for a key hash. It is a name for a
  form the consensus rule accepts already; the script template is the lowest rung.

**Address index type** (`src/script/script.{h,cpp}`).
- ycash6 gives the output `P2PQMULTISIG = 5` in `src/script/script.h`, using the type byte of the Insight index
  (`CScript::ScriptType`); 3 is its P2PK type.
- This line has the same index without a P2PK type and without `AddressIndexKey`: its post-quantum type is 3.
- So the new type is 4, the key is the same (`Hash160(0x02 || policyHash)`), and only `GetType` and `AddressHash` change.
- No smaller change will do: under type 3 a Falcon key and a policy with the same 32 bytes would share rows. Index only,
  no consensus reader.

**Wallet case labels** (`src/script/ismine.cpp`, `src/script/sign.cpp`).
- ycash6 adds the type to the labels of the forms one key cannot spend, using the `txnouttype` switches.
- This line has the same switches.
- So the same labels are added.
- No smaller change will do: without them the compiler warns and the combiner answers for an unknown type.

**Announcement** (`src/main.cpp`).
- ycash6 asks `IsPQFormHeldBack` beside its four `IsExpiringSoonTx` tests in `ProcessGetData` and `SendMessages`, using a
  relay store of shared transactions, `mempool.info` and a send loop that looks each transaction up in the pool.
- This line has the older relay code: `vInventoryToSend` holds bare ids, the send loop has no lookup and no
  expiring-soon test, `mapRelay` holds serialized transactions, `mempool` is answered at once in `ProcessMessage`, and
  the pool hands out no shared pointer.
- So the test stands at three places: `getdata` (for a transaction that has left the pool, on the one read back from
  `mapRelay`), the answer to `mempool`, and the send loop of `inv`, which looks the ids up in the pool before it takes the
  queue's lock (a YED send of the wallet holds the pool's lock while it queues an id).
- No smaller change will do: each of the three sends a transaction, or its id, on a path of its own. It is relay code: no
  block or transaction verdict reads it.
