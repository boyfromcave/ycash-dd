APPROVE 02f98313d6a2911b4216ff026fdf638a1b88764b

Re-read C (the one cloud re-read of this fix round). Branch `b7/in-hooks-policy`, eight fix commits `df8ce07cf..02f98313d`.
Reference: ycash6 `55f5f42b8` (`upgrade/pqready`, #263). Reviews answered: A and B of `df8ce07cf`. Rules: RULES-18.

No blocker. No reachable wrong behaviour found. Every finding of A and B is closed. No defect found in the fix commits.
No changed line under `src/script`, `src/consensus`, `src/primitives`; the `src/main.cpp` lines are relay only.
One sentence of the pull request text is not exact (New findings 1, a nit, text only). Two planted faults survive (Follow-ups 1, 2).

## Decisions a to d

**(a) Judged once per id, when it is about to be sent: implemented.**
`src/main.cpp:7859-7887` only sorts the queue under `cs_inventory`: known ids are dropped (`:7863`), ids that wait for the
trickle pass stay (`:7879`, `:7886`), the others go to `vInvNow` (`:7884`). `:7888-7895` judges the ids of `vInvNow` only,
with `cs_inventory` released and `mempool.cs` taken per id. `:7896-7917` sends: a held-back id is skipped at `:7905`, not
marked as known, and it is no longer in the queue, so no later pass sees it. A waiting id is not judged until the pass
that sends it. By test: `test_pq_hooks` `held_back_inv_is_judged_once` (`src/test/pq_hooks_forms_tests.cpp:890`) counts the
judgements over 5 passes without trickle and 1 with. My fault 1 (also judge the waiting ids on every pass) fails at
`:943` with `[128 != 26]`. My fault 5 (a verdict remembered for good) fails at `:959`.

**(b) Pull request text and section Compared with ycash6: implemented, with one inexact sentence.**
The fix report has the section `## Compared with ycash6` and a pull request text that names the one relay difference
("relay of a transaction that is held back"), says which switches the test asks, and says ycash6 does the same. I checked
the cited lines on both trees: ycash6 `src/main.cpp:8553`, `:8675-8676`, `:8697-8698`, `:10204-10205`, `:10257-10258`;
here `src/main.cpp:6356`, `:6484-6492`, `:7344`, `:7888-7895`, `:7905`; `PQMultisigBuilt()` true at
`src/script/pqmultisig.cpp:19`, `PQSharedBuilt()` true at `src/script/pqshared.cpp:21`. All as stated. `IsPQFormHeldBack`
has the same body on both lines. By test: `pq_forms_tests/held_back_transaction_is_not_announced`
(`src/test/pq_forms_tests.cpp:269`) states the switches and still expects the spend to be held back.
Not exact: the text says "a pooled transaction", and lists the `getdata` read of the relay store under "no effect on what
is relayed". A held-back transaction that has left the pool and is still in the relay store is refused too (New findings 1).
The section Compared with ycash6 is a section of the report, not of the quoted text; the text has one sentence on ycash6.

**(c) The lost valuepools test and the other gaps: implemented; the valuepools half in another form, sound.**
ycash6 runs `value_pool_running_totals_are_bounded` for a multisig coin and a Bonsai coin (ycash6
`src/test/pq_hooks_forms_tests.cpp:371`). Here a scheme 3 script is plain transparent value
(`src/valuepools.cpp:186`, `:243`), `ApplyBlock` refuses a parent that is not sane before it starts (`:278`), and nothing adds to
`pq3`. So the `pq3` term of `Bounded` (`:267`) cannot decide anything on this line, and the ycash6 case cannot be written.
The replacement is the test review A asked for: `value_pool_scheme_3_amount` (`src/test/pq_hooks_forms_tests.cpp:1189`),
a parent with `pq3` out of range read from a version 2 record is refused. My fault 10 (no parent test in `ApplyBlock`)
fails at `:1212`. The other gaps each have a test, and each test catches a fault of mine (Faults planted, 11 to 16):
`script_near_misses` (`:1015`), `address_near_misses_and_id_order` (`:1063`), `multisig_input_that_does_not_run`
(`:1111`), `rpc_transparent_pool_deltas` (`:1138`), `held_back_inv_is_judged_once` (`:890`).

**(d) The key_io fix as its own commit, and `src/pqkey.cpp` under ASan and UBSan: implemented.**
Three commits of one line each, one per call site, none mixed with relay code: `c0eb95d52` (`src/key_io.cpp:469`,
the twin of the ycash6 `DecodeSapling` guard), `53c1f0154` (`:541`), `53d1e5586` (`:331`; this commit also adds the test
`decoders_of_text_that_is_no_key`, `src/test/pq_forms_tests.cpp:354`). `src/support/cleanse.cpp` is untouched.
`src/pqkey.cpp` is byte for byte the file of ycash6 `55f5f42b8`. Its six calls cannot get an empty vector: `:22` after
the seed length test of `:18`, `:24` guarded, `:31` after a successful `KeyGen`, `:42` a copy of the key of a valid
object, `:67-68` arrays. Run here, a second tree of the head with the
configure line of the `sanitizers-pr` job (`-fsanitize=address,undefined`), `halt_on_error=1`: `test_pq_hooks` 38 cases
and `test_bitcoin --run_test='pq_*'` 116 cases, no runtime error. `pqkey.cpp` is used by `pq_wallet_tests`,
`pq_shared_tests` and `test_pq_hooks`. With the guard of `:541` taken out UBSan stops at `support/cleanse.cpp:20:17`,
called from `KeyIO::DecodeIVK`, in `decoders_of_text_that_is_no_key`.

## Findings of A and B

| Finding | State | Evidence |
|---|---|---|
| A1 (should): the pass without trickle has no test | closed | `held_back_inv_is_judged_once`, 5 passes with `fSendTrickle = false` (`src/test/pq_hooks_forms_tests.cpp:928-944`). Review A's fault F1 is the fix report's fault 2 |
| A2 = B1 (should): every queued id judged on every pass | closed | `src/main.cpp:7859-7917` (decision a). My fault 1 caught at `:943` |
| A3 (should): no multisig address of another network | closed | `address_near_misses_and_id_order`, 3 networks by 3 versions (`:1079-1092`). My fault 15 caught at `:1089` |
| A4 (should): the scheme 3 half of `value_pool_running_totals_are_bounded` | closed differently, sound | decision c. `value_pool_scheme_3_amount` (`:1189`); my fault 10 caught at `:1212` |
| A5 = B5 (should / nit, older): `memory_cleanse(nullptr, 0)` | closed differently, sound | a guard at each of the three call sites, not in `memory_cleanse` (lead decision d). Probe: 0 null calls in 1048 `test_bitcoin` cases and 38 `test_pq_hooks` cases (review A counted 8). Without a guard the probe stops in `decoders_of_text_that_is_no_key` (faults 6, 7, 8) |
| A6 (nit): `getdata` deserialized before it asked | closed | `src/main.cpp:6484`. My fault 4 caught at `:999` |
| A7 (nit): `-pqbonsaiheight` results of the first report | closed | withdrawn in the fix report (its finding 14). No reader of that option under `src/` |
| A8 (nit): a stored `pq3` has no row in `pq_by_scheme` | closed (kept, pinned, named as a limit) | `value_pool_scheme_3_amount` `:1258-1264` |
| A9 (nit): commits not built one by one | closed for this round by the author's statement | not repeated by me (Not verified) |
| B2 (should): relay differs from the base, the text said "no behaviour change" | closed, one sentence inexact | decision b, New findings 1 |
| B3 (should): `inv` rules without a test (no trickle, known-filter, queue) | closed | same case: `:936-937` (not sent), `:956-959` (not known: told later), `:951` (queue empty). Fault 5 caught at `:959` |
| B4 (should): six rules of the forms without a test | closed | first byte 0x20: fault 11 caught at `:1046`. 35 bytes for the index: fault 12 at `:1049`. Payload and version bytes: fault 13 at `:1075`. `==` and `<`: read, `:1094-1106`, not planted by me. `EvalScript` refusal: fault 14 at `:1132`. `valueDelta`: fault 16 at `:1174` |
| B6 (nit): data written with the switch off, opened with it on | closed (not redesigned, pool half pinned) | `pool_store_written_with_the_switch_off` (`:1270`). The index half is a limit in the fix report, no test |
| B7 (nit, older): `"height": 0` after a disconnect | closed (not changed, pinned) | `qa/rpc-tests/addressindex_disconnect_height.py` passes. My node fault 17 (`src/main.cpp:3176` writes the block height) fails at its `assert_equal(restored[0]['height'], 0)` |
| B faults 18 and 31, not caught there | closed by answer | 18 is a rule the base does not have; 31 is artificial. Agreed |
| B, what ran: `addressindex.py`, NaN cast at `src/wallet/wallet.cpp:4872` | outside this branch | `addressindex.py` fails here too at `:377`; the branch does not touch the file. The NaN cast was not looked at |

## Compared with ycash6

Method: for every file of ycash6 `55f5f42b8`, its changed lines against the changed lines of `5554fc191..02f98313d` here;
then the eight fix commits hunk by hunk. `src/net.cpp` is changed on neither line. `src/pqkey.cpp` is identical.

Identical changed lines on both: `src/policy/pqmultisigpolicy.{h,cpp}`, `src/policy/pqsharedpolicy.{h,cpp}`,
`src/script/ismine.cpp`, `src/script/sign.cpp`, `src/script/pqmultisig.{h,cpp}`, `src/wallet/wallet.cpp`,
`src/rpc/mining.cpp`, `src/rpc/blockchain.cpp`, `src/rpc/rawtransaction.cpp`, `src/Makefile.test.include`.

| Place | Difference | Reason, or finding |
|---|---|---|
| `src/main.cpp:7845-7917`, `SendMessages` | two loops with the judgement between; ycash6 has one loop over `setInventoryTxToSend` under one hold of `cs_inventory` | required: the queue here is a vector of bare ids with no pool lookup, and `YellowbackWallet::Commit` queues while it holds `mempool.cs`, so the pool cannot be asked under `cs_inventory` |
| same | one id in four is sent, and judged, on a pass without trickle; ycash6 sends only on the trickle pass | required: the older trickle rule of this line, unchanged |
| same | an id that is not in the pool is announced; ycash6 drops it | required: the behaviour of this line before the branch; its `getdata` is judged from the relay store |
| same | no expiring-soon test in the `inv` loop | required: this line never had one there |
| `src/main.cpp:6484-6492`, `getdata` | stored bytes are read back, and only while a feature waits; ycash6 holds shared transactions and reads nothing | required: `mapRelay` holds `CDataStream` here (`src/net.cpp:75`) |
| `src/main.cpp:7344` | the answer to `mempool` is in `ProcessMessage`; in `SendMessages` on ycash6 | required: where this line answers |
| `src/policy/pqfeatures.{h,cpp}` | `AnyPQFeatureWaits` is declared in the header; static on ycash6 | required by the `getdata` change above |
| `src/policy/pqfeatures.cpp:85-90` | the parent is read from `mapTx` under `pool.cs`; `pool.get()` on ycash6 | required: this pool hands out no shared pointer |
| `src/key_io.cpp:331`, `:469`, `:541` | three guards; ycash6 has one (`DecodeSapling`, its `src/key_io.cpp:617`) | `:469` and `:541` hold the code that is `DecodeSapling` there. `:331` (`DecodeSecret`) is ahead of ycash6, whose `src/key_io.cpp:477` has the unguarded call. Not a finding here; ycash6 owes the same line (Follow-ups 5) |
| `src/key_io.{h,cpp}`, `src/script/standard.cpp`, `src/script/script.cpp`, `src/valuepools.{h,cpp}`, `src/policy/policy.cpp` | no Bonsai arm (address version, `OP_3` matcher, index type, pool class and row, output gate, input size) | required: this line has no Bonsai. Held by tests with the Bonsai switch forced on |
| `src/key_io.cpp:310-314` | the multisig arm is inside the base58 branch of `DecodeDestination` | required: the shape of this decoder; same bytes, same test |
| `src/script/standard.h:66` | `CPQMultisigID` in `standard.h`; `script.h` on ycash6 | required: `CPQKeyID` lives there on this line. Same struct text |
| `src/script/script.h:618` | `P2PQMULTISIG = 4`; 5 on ycash6 | required: no P2PK index type here |
| `src/policy/policy.cpp` dust | `::minRelayTxFee`; `ONE_THIRD_DUST_THRESHOLD_RATE` on ycash6 | required: the rate that line of this code base already used |
| `src/rpc/misc.cpp:342` | `type`; `address_type` on ycash6 | required: this line's `z_validateaddress` has `type` only |
| `src/keystore.cpp`, `src/wallet/rpcwallet.cpp` | no visitor arm for `CPQMultisigID` | required: those visitors do not exist here; it compiles |
| `src/rpc/client.cpp:226-235` | argument rows here; `src/rpc/common.h` on ycash6 | required: where this line keeps them |
| tests, first round (shared cases) | every ycash6-only line is Bonsai, type 5, `AddressIndexKey`, `address_type`, the three-argument `UpdateRegtestPQFeatures`, `CCoinsViewDummy`, `PrecomputedTransactionData` or the dust rate | required: API and forms of the newer line |
| tests, fix round | 9 cases and 1 functional test that ycash6 does not have | answers to findings on this line. ycash6 has the same rules without these tests (Follow-ups 5) |
| `src/test/pq_hooks_forced.{h,cpp}` | a counter in the `HasPQSharedGroup` stub | test only |

No difference is a finding.

## New findings

1. **nit, text only** (lead decision b). Fix report, "Pull request text".
   It says "A pooled transaction ... is no longer announced and no longer sent", and it lists "`getdata` for a transaction
   that has left the pool reads its stored bytes back while a feature waits" under "with no effect on what is relayed".
   That read exists to judge the transaction: `src/main.cpp:6484-6492`. A held-back transaction that has left the pool
   (expired, evicted) and is still in the relay store (15 minutes) gets `notfound`; the parent commit sends it from
   `mapRelay`. ycash6 does the same as this branch (`src/main.cpp:8675-8676`).
   Reproduce: `test_bitcoin --run_test=pq_forms_tests/held_back_transaction_is_not_announced`, the round `use == 2`,
   `stored == true`, `pooled == false` (`src/test/pq_forms_tests.cpp:325-345`): one `tx`, one `notfound`. On the parent
   commit `ProcessGetData` has no test on that path, by reading.
   Fix: one sentence in the text ("pooled, or still in the relay store"), and move that bullet out of the "no effect" list. No code.

No new defect in the code of the fix commits.

Read for defects, with no result:
- `src/main.cpp` `SendMessages`. The lines of the old loop are kept in order. An id queued between the two holds is
  appended to the new queue and waits (the first round sent it unjudged). Two equal ids: the second look at the filter
  at `:7905` drops the second, as the single loop did. A block id is never judged and is sent as before. `fDisconnect`
  is tested again at `:7899` before the filter is touched. Lock order: `cs_main`, then `mempool.cs` alone, then
  `cs_inventory` alone; the pool is never asked under `cs_inventory`.
- `src/main.cpp` `ProcessGetData`. When nothing waits, `haveTx` is false and `isHeldBack` is false; that equals what
  `IsPQFormHeldBack` answers then (`src/policy/pqfeatures.cpp:66`, `:80`). Both use `currentHeight + 1`.
- `src/key_io.cpp`. `memory_cleanse` of an empty vector did nothing before; the guard changes no cleansed byte.
- Consensus files: `git diff df8ce07cf..02f98313d -- src/script src/consensus src/primitives` is empty. The 46 changed
  lines of `src/main.cpp` are in `ProcessGetData` and `SendMessages`. No block or transaction verdict reads them.

## Faults planted

Mine, not the author's 26. One scratch tree; `PQ_FAULT=<n>` selects one fault at run time, so each ran alone. With none
selected both suites pass (38 and 5). All reverted: the tree is back to the head plus the Sprout scratch change.
"hooks" is `test_pq_hooks`, file `src/test/pq_hooks_forms_tests.cpp`. "forms" is `test_bitcoin --run_test=pq_forms_tests`.

| # | Fault (alone) | Place | Result |
|---|---|---|---|
| 1 | the waiting ids are judged too, on every pass | `src/main.cpp:7888` | caught: hooks `held_back_inv_is_judged_once` `:943` `[128 != 26]` |
| 2 | the queue is replaced after the judgement, not before: an id queued between the two holds is lost | `src/main.cpp:7886` | **not caught**: hooks, forms, and `net_tests`, `DoS_tests`, `mempool_tests`, `pq_features_tests` pass (Follow-ups 1) |
| 3 | an id the peer already knows is judged before it is dropped | `src/main.cpp:7863` | **not caught**, same suites (Follow-ups 2) |
| 4 | `getdata` asks whether a feature waits at the tip, not at the next block | `src/main.cpp:6484` | caught: hooks `getdata_reads_the_relay_store_only_while_a_feature_waits` `:999`, unexpected exception |
| 5 | a held-back verdict is remembered for good | `src/main.cpp:7892` | caught: hooks `held_back_inv_is_judged_once` `:959`; forms `held_back_transaction_is_not_announced` `:321` |
| 6 | no guard in `DecodeSecret` | `src/key_io.cpp:331` | caught only with a null-pointer probe in `memory_cleanse` (abort): forms `decoders_of_text_that_is_no_key`. Without the probe the suite passes, 4 null calls |
| 7 | no guard in `DecodeAny` | `src/key_io.cpp:469` | same; 12 null calls |
| 8 | no guard in `DecodeIVK` | `src/key_io.cpp:541` | same; 5 null calls |
| 10 | `ApplyBlock` does not test the parent record | `src/valuepools.cpp:278` | caught: hooks `value_pool_scheme_3_amount` `:1212` |
| 11 | the matcher does not read the first byte | `src/script/standard.cpp:365` | caught: hooks `script_near_misses` `:1046`, script `1f…52c3` |
| 12 | the index type takes a script longer than 35 bytes | `src/script/script.cpp:264` | caught: hooks `script_near_misses` `:1049`, script `20…52c361` |
| 13 | the decoder does not compare the last version byte | `src/key_io.cpp:68` | caught: hooks `address_near_misses_and_id_order` `:1075` |
| 14 | a failed `EvalScript` of a multisig scriptSig is ignored | `src/policy/policy.cpp:290` | caught: hooks `multisig_input_that_does_not_run` `:1132`, scriptSig `050102` |
| 15 | every network also reads the testnet multisig version | `src/key_io.cpp:312` | caught: hooks `address_near_misses_and_id_order` `:1089`, "main reads an address of test" |
| 16 | `valueDelta` of `pq_multisig` is the delta of `transparent_pq` | `src/valuepools.cpp:589` | caught: hooks `rpc_transparent_pool_deltas` `:1174` `[0 != 40]` |
| 17 | a restored index row gets the height of the block before the spend | `src/main.cpp:3176` | caught: `qa/rpc-tests/addressindex_disconnect_height.py`, `assert_equal(restored[0]['height'], 0)` (a node built with the fault) |

16 planted (there is no number 9): 11 caught by the suites as shipped, 3 caught only with the probe (or a sanitizer), 2 not caught.

## Follow-ups

None blocks.

1. `src/main.cpp:7886`. Rule (right): the queue is replaced under the first hold, so an id that another thread queues
   while the pool is asked is kept for the next pass. Fault 2 survives. A unit test needs a second thread or a hook
   between the two holds; the rule is new in `2ee7aca01` and only reading defends it.
2. `src/main.cpp:7863`. Rule (right): an id the peer already knows is dropped before the pool is asked. Fault 3 survives.
   Cost only, no relay change. `PushInventory` refuses a known id (`src/net.h:513`), so the test would have to mark an id
   as known after it was queued, then count the judgements.
3. Fix report, pull request text: New findings 1. One sentence, before the pull request is opened.
4. `src/test/pq_forms_tests.cpp:354`, `decoders_of_text_that_is_no_key`. Faults 6, 7, 8 pass a build without
   sanitizers. The test defends the three guards only in the `sanitizers-pr` job (it runs `pq_*`). The fix report says
   so. Nothing to do unless that job is ever narrowed.
5. For ycash6, not for this branch: `KeyIO::DecodeSecret` there (`src/key_io.cpp:477`) has the same unguarded
   `memory_cleanse` that `53d1e5586` guards here; and ycash6 has none of the near-miss tests of `789fbc21f` for rules
   that are the same text on both lines.
6. nit, older than the branch: `src/key_io.cpp:454`. `DecodeAny` calls `data.clear()` on bytes that Base58Check
   decoded but that had another prefix or length; they are not cleansed afterwards (size 0). Not compared with ycash6.
7. The limits the fix report names stay open and are owed before a switch is set: index rows and pool records written
   with the switch off; a dropped announcement is not kept; `"height": 0` after a disconnect.

## What ran

Ubuntu 24.04, 4 cores, 15 GB. Build by the recipe of the first report: `libtinfo5` from the jammy archive, then both
stages of `./zcutil/build.sh -j4` with the four make variables. It works as written; the tracked files compile unchanged
(depends about 14 minutes, the tree about 11). Sapling parameters joined from the wagyu crates; both sha256 match
`zcutil/fetch-params.sh`. The binaries that ran carry the scratch change for the Sprout parameter file (a null path in
`src/init.cpp`, `src/test/test_bitcoin.cpp`, `src/gtest/main.cpp`). It is in no commit.

- `test_pq_hooks`: **38 of 38**, no error.
- `test_bitcoin --run_test=pq_forms_tests`: **5 of 5**.
- `test_bitcoin`: **1048 cases in one run, no error** (369 s). Left out, need the Sprout file: `rpc_wallet_tests/rpc_z_sendmany_internals`,
  `rpc_z_shieldcoinbase_internals`, `rpc_z_mergetoaddress_internals`, `transaction_tests/test_basic_joinsplit_verification`.
- `ycash-gtest`: **251 pass**, 1 disabled in the source. Left out: `Joinsplit.FullApiTest`,
  `TransactionBuilder.SaplingToSprout`, `TransactionBuilder.SproutToSproutAndSapling`.
- Functional, the 17 scripts the fix report names, one node of the head, Python 3.13 with `pyasyncore`, one run each:
  **16 pass**: `addressindex_disconnect_height`, `spentindex`, `timestampindex`, `getrawtransaction_insight`,
  `getrawtransaction_insight_pq`, `value_pools_by_type`, `getcoinbasetemplatefor`, `mempool_reorg`, `mempool_tx_expiry`,
  `pq_features_peer_minimum`, `decodescript`, `wallet_pq_address`, `vault_pq_relay`, `yellowback_index`,
  `pq_shared_blocks`, and the empty stub `pq_index_forms`.
  **1 fails**: `addressindex`, "Invalid address" at `qa/rpc-tests/addressindex.py:377` (the Zcash `t2` address of `:357`),
  as review B and the fix report say. The branch does not touch that file. Not run on the base by me.
  `pq_shared_blocks` passed in its one run; the author's 1-in-5 failure was not seen.
- Null-pointer probe in `memory_cleanse` (local, reverted): 0 hits in `test_pq_hooks` (38) and in `test_bitcoin` (1048).
- **ASan and UBSan**, a second tree of the head, the configure line of the `sanitizers-pr` job, `ASAN_OPTIONS=detect_leaks=0`,
  `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`: `test_pq_hooks` **38**; `test_bitcoin` `pq_*` **116**, `vault_*` **97**,
  `yellowback_*` **322** (535, the author's count), `base58_tests` 5, `key_tests` 3. No runtime error, no test error.
  With the guard of `src/key_io.cpp:541` removed: `support/cleanse.cpp:20:17: runtime error: null pointer passed as argument 1`, from `KeyIO::DecodeIVK`. Reverted.
- Planted faults: 16, one at a time (table above).
- The fix report's counts 38, 5, 1048, 251 and its functional list are confirmed,, and its sanitizer counts 535 and 38.

## Not verified

- The cost on live nodes after the fix. The unit count shows judgements, not seconds. Review B's table is of the old code.
- `inv` between two real nodes for a held-back spend, and review B's reorganisation case on live nodes. Unit tests only.
- Lock order of the new loop: read, not run. No `--enable-debug` build with `DEBUG_LOCKORDER`.
- Each fix commit built alone (the author says it did). Only the head was built here.
- `addressindex.py` and `pq_shared_blocks` on the base commit.
- The fix report's 26 faults were not planted again as such; mine overlap some of them in other forms.
- The `==` and `<` of `CPQMultisigID` by fault (a header that most of the tree includes); read only.
- The test bodies of the first round against ycash6 line by line: I compared the changed code lines of every file and
  the ycash6-only test lines, not each shared check.
- ycash6 `f325d2580` and `d9c31d746` as such; read through their squash `55f5f42b8`.
- Anything that makes or verifies a JoinSplit. The rest of the functional tier, `qa/yellowback-audit.sh`, CI, macOS, Windows.
- The sanitizer run covers the suites above only: not the whole `test_bitcoin`, not gtest, not a functional test.
