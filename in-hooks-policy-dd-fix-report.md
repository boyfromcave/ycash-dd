02f98313d6a2911b4216ff026fdf638a1b88764b

# Fix round on b7/in-hooks-policy (ycash-dd), after reviews A and B of df8ce07cf

- Code: `b7/in-hooks-policy`, eight commits on `df8ce07cf`, fast-forward, no force-push. Final head: the sha on line 1.
- Reviews answered: `in-hooks-policy-dd-A.md` and `in-hooks-policy-dd-B.md` (both CHANGES NEEDED, no blocker).
- No switch is flipped: `PQMultisigFormsBuilt()` and `pq::BonsaiBuilt()` are false (`src/script/pqmultisig.cpp:20`, `src/crypto/pq/bonsai.cpp:11`).
- Consensus code: no line changed. `src/main.cpp` changes are in `ProcessGetData` and `SendMessages` only (relay).
- ycash6 authority: the mounted repository is at `55f5f42b8` (#263), the squash of `f325d2580` and `d9c31d746`. Those two shas are not fetchable there. See Deviations.

## Commits

| Commit | Subject |
|---|---|
| `2ee7aca01` | net: the announcement test is asked once for an id, when it is about to be sent |
| `7a02c00a7` | net: getdata reads a stored transaction back only while a feature waits |
| `c0eb95d52` | key_io: the payment address decoder does not cleanse an empty buffer (twin of ycash6 `d9c31d746`) |
| `53c1f0154` | key_io: DecodeIVK does not cleanse an empty buffer |
| `53d1e5586` | key_io: DecodeSecret does not cleanse an empty buffer |
| `789fbc21f` | Tests of the rules of the forms that had no defender |
| `9db6ad9b9` | qa: getaddressutxos after a disconnect, the height of a restored row (today's answer) |
| `02f98313d` | Test: a value pool store written with the forms switch off, read with it on (today's answer) |

## Merged findings

One number per finding. A = review A, B = review B. "hooks" is `test_pq_hooks`, suite `pq_hooks_forms_tests`
(`src/test/pq_hooks_forms_tests.cpp`). "forms" is `test_bitcoin`, suite `pq_forms_tests` (`src/test/pq_forms_tests.cpp`).
Fault numbers are those of the table "Planted faults" below.

| # | Finding | Fix or answer | Test | Fault caught |
|---|---|---|---|---|
| 1 | A2, B1 (should). The `inv` test ran for every waiting id, peer and pass | Fixed, `2ee7aca01`. `SendMessages` sorts the queue first (`src/main.cpp:7851-7887`), judges only the ids of this pass (`:7888-7895`), then sends (`:7896-7917`). A waiting id costs nothing more than on the base. Lock order of `df8ce07cf` kept: the pool is asked between two holds of `cs_inventory` | hooks `held_back_inv_is_judged_once`: 128 ids, 5 passes without trickle, 1 trickle pass, 2 peers. The count of judgements is the number of ids that left the queue after each pass, and 128 per peer at the end | 1 |
| 2 | A1, B3 (should). No test for: a pass without trickle, the known-filter, the queue | Tests added. Code was right; the new loop keeps the three rules | same case: nothing held back is sent on a pass without trickle; the queue is empty after the trickle pass; the same peer is told of all 64 once the height is reached | 2, 3, 4 (and 5, 23, 24) |
| 3 | B2 (should). Relay differs from the base with every switch off; the text said "no behaviour change" | Behaviour kept (lead decision b). The claim is corrected: see "Pull request text" and "Compared with ycash6" | forms `held_back_transaction_is_not_announced` now states the switches (`:269`): forms off, Bonsai off, consensus rule on, and the spend is still held back | 6 |
| 4 | A3 (should). No test for a multisig address of another network | Test added | hooks `address_near_misses_and_id_order`: each of main, test, regtest reads and writes its own version and refuses the two others | 12 |
| 5 | A4 (should). The scheme 3 half of `value_pool_running_totals_are_bounded` is lost | Answer and test. Nothing on this line adds to `pq3`, and `ApplyBlock` refuses a parent that is not sane before it starts. So the `pq3` term of `Bounded` (`src/valuepools.cpp:269`) cannot be reached: review A's fault F4 changes no answer here (fault 18, not caught, by construction). What can be defended is defended | hooks `value_pool_scheme_3_amount`: a parent with `pq3` = -1, -MAX_MONEY-1, MAX_MONEY+1, each read from a version 2 record, is refused with "the parent's record is out of range"; a parent with `pq3` = 11 is carried on with 11 | 17 |
| 6 | A5, B5 (should / nit, older than the branch). `memory_cleanse(nullptr, 0)` | Fixed at each call site, one commit each, `support/cleanse.cpp` untouched (lead decision d): `src/key_io.cpp:469` (`c0eb95d52`, twin of `d9c31d746`), `:541` (`53c1f0154`), `:331` (`53d1e5586`). `src/pqkey.cpp` needs none: see below | forms `decoders_of_text_that_is_no_key`, in the ASan and UBSan build | 20, 21, 22 (UBSan stops) |
| 7 | B4. Matcher: the first byte must be 0x20 | Test added | hooks `script_near_misses` (12 scripts one byte away, and the Falcon key script, which is the thirteenth neighbour) | 8 |
| 8 | B4. Index type: exactly 35 bytes | Test added | hooks `script_near_misses` | 9 |
| 9 | B4. Address: payload length and last version byte | Test added | hooks `address_near_misses_and_id_order` | 10, 11 |
| 10 | B4. `CPQMultisigID` `==` and `<` must read the hash | Test added | hooks `address_near_misses_and_id_order` (two ids are two keys of a map) | 13, 14 |
| 11 | B4. A scriptSig that `EvalScript` refuses is not standard | Test added | hooks `multisig_input_that_does_not_run` (a cut push, `OP_ADD` on an empty stack, a second `OP_VERIFY`) | 15 |
| 12 | B4. `valueDelta` of `pq_multisig` | Test added | hooks `rpc_transparent_pool_deltas` (two blocks: total 540, delta 40) | 16 |
| 13 | A6 (nit). `getdata` deserialized a stored transaction before it asked whether anything waits | Fixed, `7a02c00a7`: `AnyPQFeatureWaits` is asked first (`src/main.cpp:6484`, declared `src/policy/pqfeatures.h:33`) | hooks `getdata_reads_the_relay_store_only_while_a_feature_waits` (stored bytes that are no transaction) | 7 |
| 14 | A7 (nit). The first report's results with `-pqbonsaiheight=111` | Answer: review A is right. This line has no such option; an unknown option is ignored. The two results say nothing about Bonsai heights. They are withdrawn. What holds is the unit result: scheme 3 is an unknown script and `rqb` is refused, with the Bonsai switch forced on (hooks `script_type_and_destination`, `addresses`) | existing | report rows 8, 9, 14 of the first round |
| 15 | A8 (nit). A stored record with `pq3 != 0` has no row in `pq_by_scheme` | Answer: kept, pinned, named under Limits. A row for scheme 3 would be a form this line does not have | hooks `value_pool_scheme_3_amount`: `transparent_pq` 23, rows 5 and 7 | 19 |
| 16 | A9 (nit). The commits were not built one by one | Answer: done for this round, not for the first. Each of the eight commits of this round was built alone, oldest first, and ran `test_pq_hooks` and `pq_forms_tests` without error (What ran). The ten commits of the first round were not built one by one: that is ten more builds of the tree. Named under Not verified | none | none |
| 17 | B6 (nit). Data written with the switch off, opened with it on | Answer: not redesigned (lead decision e). The value pool half is pinned; the address index half (`getaddressbalance` -40000000) is a line under Limits | hooks `pool_store_written_with_the_switch_off` | 26 |
| 18 | B7 (nit, older). `"height": 0` in `getaddressutxos` after a disconnect | Answer: not changed (lead decision e). Pinned for type 1, the same line for every type (`src/main.cpp:3176`) | functional `qa/rpc-tests/addressindex_disconnect_height.py` | 25 |
| 19 | B faults 18 and 31, not caught there | Answer: no change. Fault 18 is a rule the base does not have (expiring-soon for the relay store). Fault 31 is artificial (a policy hash that starts with 00) | none | none |
| 20 | B, what ran: `addressindex.py` fails; a NaN cast at `src/wallet/wallet.cpp:4872` | Answer: both are outside this branch. Confirmed here for `addressindex.py`: `qa/rpc-tests/addressindex.py:357` holds a Zcash `t2` address, "Invalid address" at `:377`. Under Limits | none | none |

### Finding 6, the other `memory_cleanse` calls

Checked by reading, every call under `src/` outside secp256k1, leveldb and univalue.

- `src/pqkey.cpp:22`: the seed copy. `Set` returns at `:18` unless `seedIn.size() == pq::SeedSize(scheme)`, which is 48 for both schemes. Never empty. The form the lead named (a cleanse of an empty seed copy before its length is judged) is on neither line: ycash6 `src/pqkey.cpp:18-22` is the same text.
- `src/pqkey.cpp:24`: guarded. `:31`: after a successful `KeyGen`, the secret key has its full size. `:42`: a copy of `sk` of a valid key. `:67`, `:68`: arrays.
- `src/key_io.cpp:211`, `:226`, `:227`, `:249`, `:264`, `:265`, `:344`, `:391`, `:519`, `:520`: encoders, the buffer holds a prefix or a serialized key. `:448`, `:449`, `:464`, `:536`: after a length test that passed.
- `src/crypto/pq/sign.cpp:53`, `:98`, `:105`: sized vectors. `:57`: guarded.
- `src/wallet/rpcdump.cpp:523`, `:746`, `src/wallet/wallet.cpp:7174`: after a hex length test. The `&s[0]` calls on a `std::string` are never null.
- `src/wallet/crypter.*`, `src/wallet/db.h`, `src/support/*`: sized keys, database buffers, allocators. Not reached by this branch.

## Planted faults

One scratch tree holds all of them. `PQ_FAULT=<n>` selects one at run time. With none selected every suite passes.
Faults 20 to 22 ran in the ASan and UBSan tree. Fault 25 ran through the functional test.

| # | Fault (alone) | File | Caught by | First failing check |
|---|---|---|---|---|
| 1 | every queued id is judged on every pass (the code of `df8ce07cf`) | `main.cpp` | hooks `held_back_inv_is_judged_once` | `:943` `forced::relayJudgements == (int)(2 * K - waiting.size())` [167 != 39] |
| 2 | held back only on the trickle pass (A F1, B 17) | `main.cpp` | same | `:937` `asSet(sent) == Minus(plains, q)` |
| 3 | a held-back id is marked as known to the peer (B 14) | `main.cpp` | same | `:956` `Queued(peer) == forms` |
| 4 | a held-back id stays in the queue (B 15) | `main.cpp` | same | `:936` `!Minus(forms, q).empty()` |
| 5 | no second look at the known-filter | `main.cpp` | same | `:971` two equal ids are sent twice |
| 6 | the relay test asks `PQMultisigFormsBuilt()` | `main.cpp` | forms `held_back_transaction_is_not_announced` | `:312` `SentInv(asks) == expected` |
| 7 | `getdata` always reads the stored bytes back | `main.cpp` | hooks `getdata_reads_the_relay_store_only_while_a_feature_waits` | `:999` unexpected exception |
| 8 | the matcher does not read the length byte (B 4) | `script/standard.cpp` | hooks `script_near_misses` | `:1046` script `1f…52c3` |
| 9 | index type for a longer script (B 32) | `script/script.cpp` | hooks `script_near_misses` | `:1049` script `20…52c361` |
| 10 | the decoder takes a longer payload (B 8) | `key_io.cpp` | hooks `address_near_misses_and_id_order` | `:1073` 33 bytes after the version |
| 11 | the decoder ignores the last version byte (B 9) | `key_io.cpp` | same | `:1075` |
| 12 | the decoder also takes the mainnet version (A F7) | `key_io.cpp` | same | `:1089` "test reads an address of main" |
| 13 | `CPQMultisigID ==` ignores the hash (B 5) | `script/standard.h` | same | `:1096` `a != b && !(a == b)` |
| 14 | `CPQMultisigID <` ignores the hash (B 6) | `script/standard.h` | same | `:1099` `(a < b) != (b < a)` |
| 15 | a failed `EvalScript` of a multisig scriptSig is ignored (B 23) | `policy/policy.cpp` | hooks `multisig_input_that_does_not_run` | `:1132` scriptSig `050102` |
| 16 | `valueDelta` shows the total (B 27) | `valuepools.cpp` | hooks `rpc_transparent_pool_deltas` | `:1174` [540 != 40] |
| 17 | `IsSane` without the scheme 3 amount | `valuepools.cpp` | hooks `value_pool_scheme_3_amount`; forms `value_pool_record_versions` | `:1210` `!read.IsSane()`; forms `:245` |
| 18 | `Bounded` without the scheme 3 amount (A F4) | `valuepools.cpp` | **nothing, by construction** (finding 5) | none: no answer changes on this line |
| 19 | the scheme 3 amount is shown in the row of scheme 2 | `valuepools.cpp` | hooks `value_pool_scheme_3_amount` | `:1264` [18 != 7] |
| 20 | no guard in `DecodeSecret` | `key_io.cpp` | forms `decoders_of_text_that_is_no_key`, ASan and UBSan build | `support/cleanse.cpp:20:17: runtime error: null pointer passed as argument 1` |
| 21 | no guard in `DecodeAny` | `key_io.cpp` | same | same, from `KeyIO::DecodePaymentAddress`, test line `:359` |
| 22 | no guard in `DecodeIVK` | `key_io.cpp` | same | same |
| 23 | `inv` does not ask (row 54 of the first round) | `main.cpp` | hooks and forms | hooks `:937`; forms `:321` |
| 24 | `inv` asks for the tip, not the next block (row 55) | `main.cpp` | hooks and forms | hooks `:959`; forms `:321` |
| 25 | a restored index row gets the height of the spending block | `main.cpp` | functional `addressindex_disconnect_height.py` | `assert_equal(restored[0]['height'], 0)` |
| 26 | `IsSane` without the multisig amount | `valuepools.cpp` | hooks `pool_store_written_with_the_switch_off`; forms `value_pool_record_versions` | `:1313` `!ApplyBlock(...)`; forms `:248` |

26 planted, 25 caught, 1 changes no answer (18). Faults 20 to 22 pass unseen in a build without sanitizers: that test defends them only in the sanitizer job.
The 81 faults of the first round were not planted again, except rows 54 and 55 (here 23 and 24), which sit in the rewritten loop.

## Compared with ycash6

Authority: ycash6 `55f5f42b8` (the squash of `f325d2580` plus `d9c31d746`). Lines below are of that tree and of this branch's final head.

**Relay with every switch off (lead decision b).** ycash6 does the same as this line.

- The relay test does not ask the forms switch on either line. It asks the consensus rules' switches, which are on:
  `PQMultisigBuilt()` true (ycash6 `src/script/pqmultisig.cpp:19`; here `src/script/pqmultisig.cpp:19`),
  `PQSharedBuilt()` true (ycash6 `src/script/pqshared.cpp:23`; here `src/script/pqshared.cpp:21`).
  `HasPQMultisigInput` is `PQMultisigBuilt() && …` on both (`src/policy/pqmultisigpolicy.cpp:10`).
  `PQFeatureRelayRefusal` is the same text on both (`src/policy/pqfeatures.cpp:50-51`).
- `IsPQFormHeldBack`: ycash6 `src/main.cpp:8553`; here `src/main.cpp:6356`. Same body.
- So on ycash6 too a pooled multisig or shared-signature spend that the next block cannot take (after a
  reorganisation to below the first-use height) is left out of `mempool` answers, announcements and `getdata`,
  with `PQMultisigFormsBuilt()` false. ycash6's merged text says so ("One relay difference from the parent").

| Path | ycash6 | Here |
|---|---|---|
| `getdata`, relay store | `src/main.cpp:8675-8676` | `src/main.cpp:6484-6492` (stored bytes read back, only while a feature waits) |
| `getdata`, pool | `src/main.cpp:8697-8698` | `src/main.cpp:6492` |
| answer to `mempool` | `src/main.cpp:10204-10205`, in `SendMessages` | `src/main.cpp:7344`, in `ProcessMessage` |
| announcement (`inv`) | `src/main.cpp:10257-10258` | `src/main.cpp:7888-7895`, `:7905` |

**The `inv` test, judged once (lead decision a).** Matched to ycash6 `src/main.cpp:10236-10281`, the loop over `setInventoryTxToSend`:

| Step | ycash6 | Here |
|---|---|---|
| the id leaves the queue | `:10242` | `:7884` and `:7886` (the queue keeps only the waiting ids) |
| known to the peer: dropped | `:10244` | `:7863` |
| pool lookup | `:10248` | `:7892` |
| held back: dropped, not marked as known | `:10258` | `:7893-7894`, `:7905` |
| marked as known, sent | `:10280`, `:10261` | `:7908`, `:7910` |

Differences that stay, each from the older relay code of this line:

- ycash6 judges only on the trickle pass (it sends only then). Here one id in four goes out on other passes too, and is judged then, once.
- ycash6 drops an id that is no longer in the pool (`:10249-10251`). Here it is announced, as before this branch; its `getdata` is judged from the relay store.
- ycash6 tests expiring-soon in the same loop (`:10257`). This line's `inv` loop never had that test and still has none.
- ycash6 holds `pto->cs_inventory` over the whole loop (from `:10154`). Here the pool is asked between two holds, because `YellowbackWallet::Commit` queues an id while it holds `mempool.cs` (`src/yellowback/wallet.cpp:75`, `:130`).

**`memory_cleanse` (lead decision d).** ycash6 guards one call, `DecodeSapling` (`src/key_io.cpp:617`). This line has no `DecodeSapling`:
the same code is the tail of `DecodeAny` (`src/key_io.cpp:469`) and of `DecodeIVK` (`:541`). `DecodeSecret` (`:331` here, `:477` on ycash6)
has the same form on both lines; ycash6 has no guard there. Reported, not changed there (read only).
`src/pqkey.cpp`: both lines test the seed length before the copy (`:18` here, `:18` there).

**`AnyPQFeatureWaits`.** Static on ycash6 (`src/policy/pqfeatures.cpp:57`), declared in the header here (`src/policy/pqfeatures.h:33`). ycash6 needs no such call: its relay store holds shared transactions, nothing is read back.

## Pull request text

> # Hooks for addresses, the address index, value pools and relay policy on this line (IN-4b)
>
> Twin of ycash6 #263. Plan: `docs/plans/beta7/sections/00-integration.md`, IN-4b. The places outside consensus where
> Falcon multisig and shared signatures will be visible get their type, their call and their test.
>
> Nothing is switched on: `PQMultisigFormsBuilt()` is new and false, and this line never has Bonsai. No block or
> transaction verdict reads this code. With the switch off the node answers as its parent commit does in script
> types, addresses, index rows, value pools, standardness, sigop counts and every RPC that was compared.
>
> **One thing differs from the parent commit, with every switch off: relay of a transaction that is held back.**
> A pooled transaction that the mempool would refuse for the next block as "not yet" (a Falcon multisig or
> shared-signature spend while the first-use height is still ahead) is no longer announced and no longer sent. The
> pool can hold one after a reorganisation to below the first-use height. The test asks the consensus rules'
> switches (`PQMultisigBuilt()`, `PQSharedBuilt()`), which are on. It does not ask `PQMultisigFormsBuilt()`.
> ycash6 #263 does the same.
>
> Measured by review B on regtest (PQREADY 103, Falcon on, `-pqfeaturesuseheight=112`; a valid Falcon multisig spend
> sent at tip 111, then `invalidateblock` back to tip 108; 40 peers):
>
> | | parent commit | this branch |
> |---|---|---|
> | peers told of it by `mempool` | 39 of 39 | 0 of 40 |
> | `getdata` x50 from each peer | 1950 of 1950 sent | 0 of 2000 sent |
>
> (One of 40 peers did not connect to the parent's node. A plain spend beside it was served to every peer on both.)
> Once the next block can take the transaction it is served to `mempool` and `getdata` again. A dropped announcement
> is not kept: the peer hears of it when the id is queued again (the wallet's repeat) or when it asks.
>
> Also different from the parent, with no effect on what is relayed:
> - `SendMessages` sorts a peer's queue, asks the held-back test for the ids it is about to send, then sends. An id
>   is judged once per peer. The pool is asked between two holds of `cs_inventory`.
> - `getdata` for a transaction that has left the pool reads its stored bytes back while a feature waits.
> - `KeyIO::DecodeSecret`, `DecodePaymentAddress`, `DecodeViewingKey`, `DecodeSpendingKey` and `DecodeIVK` no longer
>   call `memory_cleanse` on a buffer that was never allocated (text that is no key; `memset` on a null pointer).
>
> This line never has Bonsai: scheme 3 stays an unknown script and an `rqb` address is refused. The value-pool record
> is ycash6's (version 1 while the new amounts are 0, version 2 otherwise, both read), and so are the bytes of the
> `sqk` / `tqk` / `rqk` address. The index type of multisig is 4 here.
>
> Left for the packages that set a switch: what a flip means for outputs already on a chain (index rows and pool
> records written with the switch off), and the height of an index row restored by a disconnect, which is 0 today.

## What ran

All at the final code head, Linux x86_64, Ubuntu 24.04, 4 cores. Build by the recipe of the first report (clang 18.1.8 from
depends, `libtinfo5` from the jammy archive, the four make variables on both stages). The tracked files compile unchanged.

The unit binaries and the node carry the scratch change for the Sprout parameter file (Deviations). Sapling parameters joined from the wagyu crates; both sha256 match `zcutil/fetch-params.sh`.

- `test_bitcoin`: **1048 of 1052 cases pass** in one run, no error. Left out, need the Sprout file: `rpc_wallet_tests/rpc_z_sendmany_internals`, `rpc_z_shieldcoinbase_internals`, `rpc_z_mergetoaddress_internals`, `transaction_tests/test_basic_joinsplit_verification`. (1047 before this round, plus `decoders_of_text_that_is_no_key`.)
- `test_bitcoin --run_test=pq_forms_tests`: 5 of 5.
- `test_pq_hooks`: **38 of 38** (30 before this round, 8 new).
- `ycash-gtest`: **251 pass**, 1 disabled in the source. Left out, need the Sprout file: `Joinsplit.FullApiTest`, `TransactionBuilder.SaplingToSprout`, `TransactionBuilder.SproutToSproutAndSapling`. That is as far as it runs here.
- **ASan and UBSan** (the configure line of the `sanitizers-pr` job; `ASAN_OPTIONS=detect_leaks=0`, `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`), a second tree with the content of the final head:
  - `test_bitcoin --run_test='vault_*,pq_*,yellowback_*'`: **535 cases, no runtime error, no test error.**
  - `test_pq_hooks`: **38 cases, no runtime error, no test error.**
  - With one of the three guards taken out (faults 20, 21, 22): UBSan stops at `support/cleanse.cpp:20:17`.
- Functional, 17 scripts, one node binary of the final head, Python 3.13 with `pyasyncore`:
  - 15 pass: `addressindex_disconnect_height` (new), `spentindex`, `timestampindex`, `getrawtransaction_insight`, `getrawtransaction_insight_pq`, `value_pools_by_type`, `getcoinbasetemplatefor`, `mempool_reorg`, `mempool_tx_expiry`, `pq_features_peer_minimum`, `decodescript`, `wallet_pq_address`, `vault_pq_relay`, `yellowback_index`, and the empty stub `pq_index_forms` (tests nothing).
  - `addressindex`: **fails**, "Invalid address" at `:377` for the Zcash `t2` address of `:357`. Review B saw the same on head and base. Not run on the base by me.
  - `pq_shared_blocks`: **4 of 5 runs pass.** The first run died in the step "Below PQREADY the mempool and the template drop a shared spend": the node stopped on `wallet/wallet.cpp:2047: CWallet::DecrementNoteWitnesses: Assertion 'nWitnessCacheSize > 0' failed`. The machine was also compiling the sanitizer tree and running gtest. Four later runs pass, one of them beside another test. The assertion is in wallet code this branch does not touch. Not explained. See Not verified.
  - `mempool_reorg` and `mempool_tx_expiry` failed once before they passed: my restart of the run had left a half-made chain cache (`qa/cache`). With a fresh cache both pass.
- Branch-touched functional tests: this branch touches no functional test other than the new one. The list above is the address index tests plus the scripts the first round ran.
- Each commit of this round was built alone, oldest first, and ran `test_pq_hooks` and `pq_forms_tests`: 31/4, 32/4, 32/4, 32/4, 32/5, 37/5, 37/5, 38/5 cases, no error.
- Planted faults: 26, one at a time. 25 caught, 1 changes no answer.

## Deviations

- **ycash6 shas.** `f325d2580` and `d9c31d746` are not in the mounted repository and cannot be fetched (`couldn't find remote ref`). The mounted head `55f5f42b8` is their squash (#263; its text names the `DecodeSapling` fix). Every ycash6 line in this report is of `55f5f42b8`.
- **Twin of `d9c31d746`.** This line has no `DecodeSapling`. The guard is in `DecodeAny`, which holds that code (`c0eb95d52`).
- **`SendMessages` is restructured, not patched.** One loop became two with the judgement between them. The lines of the old loop are unchanged; its send part now runs in the second loop. Chosen over a pre-pass that repeats the known-filter and trickle tests, which would have doubled the base's work per waiting id. Side effect: an id queued while the pool is asked now waits for the next pass (the first round sent it unjudged).
- **`AnyPQFeatureWaits` is no longer static** (finding 13). ycash6 keeps it static.
- **Existing tests changed.** `pq_forms_tests/held_back_transaction_is_not_announced`: one check added (`:269`), none removed. `src/test/pq_hooks_forced.{h,cpp}`: a counter, `forced::relayJudgements`. No finding reversed a test.
- **Finding 5 has no ycash6-shaped test.** The scheme 3 half cannot run here (no scheme 3 coin). Replaced as the table says.
- **Scratch change for the test binaries**, as in the first round: a null Sprout parameter path in `src/init.cpp`, `src/test/test_bitcoin.cpp`, `src/gtest/main.cpp`, and the file-exists test in `src/init.cpp`. In no commit.
- **Python 3.13** in this container has no `asyncore`: the functional tests ran with the `pyasyncore` package in a venv.
- A new functional test is listed in `qa/pull-tester/rpc-tests.py` after `addressindex.py`.

## Limits

- **Index data written with the forms switch off, opened with it on** (B6). `getaddressbalance` of a multisig address goes negative by the amount of each coin funded before the flip and spent after it (review B: -40000000). No test here: a unit test cannot connect a block with the index on. Owed before the switch is set.
- **Pool data, same case** (B6): the block that spends such a coin and the blocks after it are not monitored. Pinned by `pool_store_written_with_the_switch_off`.
- **`"height": 0`** in `getaddressutxos` for an output restored by a disconnect, unless the spend took the last unspent output of its transaction (B7). Every index type. Pinned for type 1.
- **A stored record with a scheme 3 amount** (a store of a ycash6 node) is counted in `transparent_pq` and has no row in `pq_by_scheme`: the rows do not add up to the pool. Pinned.
- **An id that is not in the pool is announced** without a judgement, as before this branch. Its `getdata` is judged from the relay store. A transaction whose parent is neither in the pool nor unspent in the tip is judged with an empty coin.
- **A held-back announcement is dropped, not kept.** The peer is told only if the id is queued again (the wallet's repeat, or a `mempool` request).
- **Cost that remains**, per id about to be sent and per peer: one pool lookup, then per input one pool or coins-cache lookup. A waiting id costs nothing. Not measured again on live nodes: review B's table (3.45 s against 0.30 s) is of the old code.
- `addressindex.py` fails on this head as review B saw on head and base (`:357`, a Zcash `t2` address). Not from this branch, not fixed here.
- The NaN cast at `src/wallet/wallet.cpp:4872` that review B's sanitizer run reported is outside this branch and outside the suites of lead decision (d). Not looked at.

## Not verified

- **The cost on live nodes.** Review B's measurement (40 peers, 4 transactions of 4000 inputs) was not repeated. The unit count shows the judgements, not seconds.
- **`inv` between two real nodes** for a held-back spend, and the reorganisation of review B's finding 2 on live nodes. The table in the pull request text is review B's, of `df8ce07cf`. Here: unit tests only.
- **Lock order of the new loop.** Read, not run: no `--enable-debug` build with `DEBUG_LOCKORDER`. The order is the one of `df8ce07cf` (pool lock never taken while `cs_inventory` is held).
- **The `pq_shared_blocks` failure** (1 run of 5). Not reproduced, not traced, not run on the base commit.
- **`addressindex.py` on the base commit.** Taken from review B.
- **The ten commits of the first round** were not built one by one (finding 16). Only this round's eight were.
- **The sanitizer run covers the suites of lead decision (d) only.** Not the whole `test_bitcoin`, not gtest, not a functional test.
- **ycash6 `f325d2580` and `d9c31d746` as such.** Read through their squash `55f5f42b8`.
- Anything that makes or verifies a JoinSplit (no Sprout parameter file). The 4 `test_bitcoin` cases and 3 gtest cases named above.
- The rest of the functional tier, `qa/yellowback-audit.sh`, CI, macOS, Windows.
- The 79 faults of the first round that were not planted again.
