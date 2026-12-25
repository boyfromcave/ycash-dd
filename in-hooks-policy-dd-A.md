CHANGES NEEDED

Reviewer A, twin comparison. Reviewed head `df8ce07cf8ea5ca3e8e0471ba2f52956bf63c9b5` (ten commits on `5554fc191`).
Twin: ycash6 `f325d25803eb8920ee800b1a4a216a492097b6a6` (eleven commits on `0f32cd264`).

No blocker. Four should findings on this branch, one should finding in code the branch does not touch, four nits.
No consensus verdict changes while the switches are off. All tests that ran pass.

## Findings

1. **should** — `src/main.cpp:7894`. The held-back test of the pass that does not trickle has no test.
   Input: `SendMessages(p, &peer, false)` with a held-back id in the queue (one in four ids is sent at once on that pass).
   `held_back_transaction_is_not_announced` calls `SendMessages(p, &peer, true)` only (`src/test/pq_forms_tests.cpp:318`).
   Fault F1 (`if (fSendTrickle && ...)` at 7894) passes both suites. The code is right; no test defends it.

2. **should** — `src/main.cpp:7849-7860`. Every queued id is judged on every pass, for every peer, before the
   known-filter and before the trickle test. ycash6 judges an id once, when it is sent.
   Input: mainnet (`UPGRADE_PQREADY` has no height, `src/chainparams.cpp:144`; `PQSharedBuilt()` and `PQMultisigBuilt()`
   are true, so `AnyPQFeatureWaits` is true at every height), 100 peers, one pool transaction with 500 inputs.
   Three in four ids stay in `vInventoryToSend` until the peer is the trickle peer, about one pass in N. So the id is
   judged about N times per peer here, once per peer on ycash6. Each judgement is 500 lookups under `cs_main` and
   `mempool.cs`, plus a copy of the queue per pass. This runs today with every switch of this branch off.
   Argued from the code, not measured. A way out: judge only the ids the pass is about to send, or keep the verdict per id and tip.

3. **should** — `src/key_io.cpp:312`. No test gives a multisig address of another network.
   Input: an `sqk…` address (version `4ddd99`) to a regtest node with the forms switch forced on.
   Fault F7 (the decoder also takes the mainnet version) passes both suites. The rule "one version per network" is shared
   with ycash6 and has no defender here.

4. **should** — `src/valuepools.cpp:269`. A test case of ycash6 is lost. There
   `value_pool_running_totals_are_bounded` runs for a multisig coin and for a Bonsai coin; here only for multisig
   (`src/test/pq_hooks_forms_tests.cpp:362`). Nothing replaces the scheme 3 half.
   Fault F4 (`r.pq3` taken out of `Bounded`) passes both suites.
   Input for a test that fits this line: a parent record with `pq3 = -MAX_MONEY - 1` (read from a version 2 record); `ApplyBlock` must refuse.

5. **should, not from this branch** — `memory_cleanse(nullptr, 0)` reaches `std::memset` at `src/support/cleanse.cpp:20`.
   The same call as in the UBSan failure of the ycash6 twin exists here. Proven with a probe in `memory_cleanse`
   (local, reverted): 8 hits in `test_bitcoin`, 0 in `test_pq_hooks`, 0 in `ycash-gtest`.
   - `src/key_io.cpp:331`, `KeyIO::DecodeSecret`: the string is not base58, `data` was never allocated.
     Hit by `base58_tests/base58_keys_invalid` (1 hit).
   - `src/key_io.cpp:469`, `DecodeAny` (through `KeyIO::DecodePaymentAddress`): base58 fails, then `data.clear()`, the
     bech32 prefix does not match. Hit from `z_validateaddress`, `z_getbalance`, `z_sendmany`, `z_mergetoaddress` and
     the `AsyncRPCOperation_sendmany` constructor in the wallet RPC tests (7 hits).
   - `src/key_io.cpp:541`, `KeyIO::DecodeIVK`: same shape (wrong prefix, empty `data`). By reading; no test reaches it.
   - `src/pqkey.cpp:22`, `:31`, `:42`: not reached with an empty vector (seed size is checked first; `skOut` is cleansed
     after a successful `KeyGen`). `:24` is guarded.
   Base `5554fc191` has all of these lines; the diff of this branch touches none of them, and its new tests do not
   reach them (they decode valid base58). One guard in `memory_cleanse` (`if (len == 0) return;`) closes every site.

6. **nit** — `src/main.cpp:6483-6489`. `getdata` deserializes a relay-store transaction before it asks whether any
   feature waits. One deserialization per request, also where nothing can be held back. The report names it under Limits.

7. **nit** — the report. `-pqbonsaiheight` does not exist on this line (`doc/pqready.md:477`; no reader under `src/`),
   and unknown options are ignored. The results "Run with `-pqbonsaiheight=111`" and "a scheme 3 spend at height 114
   is REJECTED" are true with or without the option. They show nothing about Bonsai heights.

8. **nit** — `src/valuepools.cpp:593-600`, `src/valuepools.h:73`. A version 2 record with `pq3 != 0` (a store of a
   ycash6 node) is counted in `transparent_pq` and shown in no `pq_by_scheme` row. The rows no longer add up to the
   pool. No test. The report names it under Limits.

9. **nit** — the ten commits were not built one by one, by the author or by me. Only the head.

## Differences from ycash6, each judged

Compared commit by commit (table below), then function by function on the added and removed lines of each file.

| ycash6 commit | Here | Result |
|---|---|---|
| 7f04bd5 | 8d48ade | same, less Bonsai and less three visitor arms (below) |
| f55061d | 7d4e2fc | same, less Bonsai; type 4 |
| 1179bd5 | f8da76e | same, less Bonsai; dust rate of this line |
| 65d148a | 167545a + df8ce07 | different relay code (below) |
| 47f66f3 | 51f2927 | identical lines |
| 9c4733c | 2df4d06 | pool read differs (below) |
| ea09e3d + code of cef3cd2, f325d25 | eb42b24 | `isscript` and the range error text are both here |
| none (`rpc/common.h` there) | afb4d5a | rows equal to ycash6 `src/rpc/common.h:318-327`, checked row by row |
| 9dc1d8d, f3973a4, tests of cef3cd2, f325d25 | 904c52c | see Tests |

Identical added lines on both lines: `policy/pqfeatures.h`, `policy/pqmultisigpolicy.{h,cpp}`, `policy/pqsharedpolicy.{h,cpp}`,
`rpc/blockchain.cpp`, `rpc/mining.cpp`, `rpc/rawtransaction.cpp`, `wallet/wallet.cpp`, `script/ismine.cpp`, `script/sign.cpp`,
`script/pqmultisig.{h,cpp}`, `test/pq_hooks_forced.{h,cpp}`, `Makefile.test.include`.

| Place | Difference | Judgement |
|---|---|---|
| `src/script/script.h:618` | `P2PQMULTISIG = 4` (5 there) | justified: no P2PK type here. Test pins 3 and 4 |
| `src/script/standard.h:66` | `CPQMultisigID` in `standard.h` (`script.h` there) | justified: `CPQKeyID` lives there. Same struct, byte for byte |
| `src/script/standard.cpp` `MatchPayToPQKeyHash`, `GetScriptForPQKey` | no `OP_3` arm behind `pq::BonsaiBuilt()` | justified, and safer: `GetScriptForPQKey` is reached from consensus and is not touched at all |
| `src/script/script.cpp` `IsPQPKHForIndex` | no `OP_3` arm | justified |
| `src/script/script.cpp` | no `AddressIndexKey` | justified: this line has none |
| `src/key_io.cpp` | no `PQBonsaiAddressVersion`, no `BonsaiVersionIfBuilt`, no scheme 3 arm in the encoder | justified. Multisig bytes equal on all three networks |
| `src/key_io.cpp:310-314` | multisig arm inside the base58 branch of `DecodeDestination` | justified: same data, same test, same result |
| `src/key_io.cpp`, `src/keystore.cpp`, `src/wallet/rpcwallet.cpp` | no arms in `DecodePaymentAddress`, `DecodeLegacyPaymentAddress`, `GetUFVKMetadataForAddress`, `listaddresses` | justified: those visitors do not exist here; it compiles; the tests hold that `DecodePaymentAddress(rqk)` is invalid |
| `src/policy/policy.cpp:145` | output gate asks multisig only | justified |
| `src/policy/policy.cpp:164` | dust with `::minRelayTxFee` (`ONE_THIRD_DUST_THRESHOLD_RATE` there) | justified: the rate this line already used on that line of code |
| `src/policy/policy.cpp` `PQSpendInputSize` | no Bonsai size | justified |
| `src/valuepools.cpp` `ClassifyTransparentScript`, `SchemeName`, `AddOutput`, `pq_by_scheme` | no scheme 3 | justified; consequence is nit 8 |
| `src/valuepools.h` `Record` | `pq3` kept, never added to | justified: serialization code is identical, so the stored bytes are |
| `src/main.cpp:6481-6491` | `getdata`: one test, on the pool's transaction or on the one read back from `mapRelay` | justified: `mapRelay` holds bytes here. Nit 6 |
| `src/main.cpp:7343` | the `mempool` answer is in `ProcessMessage` | justified: that is where this line answers |
| `src/main.cpp:7847-7860`, `:7894` | send loop: ids copied, looked up in the pool, then dropped in the loop | shape justified by the lock order (`YellowbackWallet::Commit` holds `mempool.cs` while it queues). Cost is finding 2, test gap is finding 1 |
| `src/main.cpp` send loop | an id that is not in the pool is still announced (ycash6 skips it) | justified: old behaviour of this line; its `getdata` is then judged from `mapRelay` |
| `src/policy/pqfeatures.cpp:83-96` | parent read from `mapTx` under `pool.cs` (`pool.get()` there) | justified: no shared pointer here. Same answers, held by `relay_refusal_without_copies` |
| `src/rpc/misc.cpp:342` | `type` (`address_type` there) | justified: this line's `z_validateaddress` says `type` for every kind (`:257`, `:270`, `:331`) |
| `src/rpc/client.cpp:226-235` | rows here, `common.h` there | justified; same arguments |

No difference is a defect in the shared rules. The defects found are in what only this line has (findings 1, 2) or in tests (3, 4).

## Consensus reach, switches off

- `PQMultisigFormsBuilt()` is false (`src/script/pqmultisig.cpp:20`). `MatchPQMultisig` returns false first, so `Solver`,
  `ExtractDestination`, `ClassifyTransparentScript`, `GetPQDustThreshold` and `GetPQSigOpCount(tx, view)` answer as before.
- `IsPQMultisigForIndex` asks the switch first: `GetType` and `AddressHash` are unchanged. Their callers in
  `src/main.cpp` (3107, 3164, 3492, 3559) write the address index only.
- `PQMultisigOpcodeSigOps()` is 0 and `PQSharedPolicyRoles` is empty: `GetPQSigOpCount` is unchanged. Its callers are
  `AcceptToMemoryPool` (`src/main.cpp:2012`), the miner, `vault::RecheckPQScripts` and wallet code. No block rule.
- `valuepools::BlockConnected` (`src/main.cpp:3736`) returns nothing and rejects nothing.
- `src/consensus`, `src/primitives`, `src/script/interpreter.*`: no changed line.
- The three new calls in `src/main.cpp` are in `ProcessGetData`, the `mempool` answer and `SendMessages`. Relay only.
- Missing Bonsai arm: nothing on this line can make a scheme 3 script, address, index row or pool amount. Tests hold
  that with the Bonsai switch forced on.
- Fault F6 (matcher without the switch) is caught by `pq_forms_tests/not_switched_on` in the build as shipped.

When the switch is flipped the index type and pool class of existing outputs change. That is the report's first limit and the same on ycash6.

## Tests against ycash6

Cases: `pq_forms_tests` 4 here, 3 there (new: `multisig_call_arguments`). `pq_hooks_forms_tests` 16 and 16, same names.
Checks (lines with `BOOST_CHECK`/`BOOST_REQUIRE`): 56 against 53, 198 against 202.

- Lost with reason (no Bonsai on this line): the Bonsai `Solver`/destination/address/index/pool/dust/`PQScriptScheme`
  expectations, the loop over a Bonsai height, the `pq_by_scheme` row 3. Each is replaced by "still unknown with the switch on".
- Lost without a replacement: the scheme 3 half of `value_pool_running_totals_are_bounded` (finding 4);
  `AddressIndexKey` (no such function here, fine).
- Multisig coin in place of a Bonsai coin (`relay_refusal_with_two_parents`, `relay_refusal_without_copies`): the same
  cases, same positions, same expected coins; the unspendable output is `OP_RETURN OP_CHECKPQMULTISIG`. `Switches(true, false)`
  is needed because Bonsai would wait at every height. One thing is weaker: ycash6 tells two refusal reasons apart in
  the mixed cases (`pq-bonsai-not-yet` against `pq-multisig-not-yet`); here both coins give the same text. Accepted: this line has one reason.
- `held_back_transaction_is_not_announced`: a real `mempool` message, and `getdata` for pool only, pool and store, store
  only. More than ycash6 for `getdata`. Less for `inv`: finding 1.

## Planted faults (one at a time, each reverted)

| # | Fault | File | Caught by |
|---|---|---|---|
| F1 | held-back test only when `fSendTrickle` | `src/main.cpp:7894` | **nothing** (finding 1) |
| F2 | `getdata` does not read the relay store | `src/main.cpp:6486` | `pq_forms_tests/held_back_transaction_is_not_announced`, `pq_forms_tests.cpp:339` |
| F3 | `P2PQMULTISIG = 5` | `src/script/script.h:618` | `pq_hooks_forms_tests/address_index_type`, `:318` |
| F4 | `Bounded` without `pq3` | `src/valuepools.cpp:269` | **nothing** (finding 4) |
| F5 | `z_validateaddress` says `address_type` | `src/rpc/misc.cpp:342` | `pq_hooks_forms_tests/rpc_address_answers` (exception) |
| F6 | `MatchPQMultisig` does not ask the switch | `src/script/standard.cpp:364` | `pq_forms_tests/not_switched_on`, `:134`; `pq_hooks_forms_tests/script_type_and_destination`, `:157` |
| F7 | decoder also takes the mainnet multisig version | `src/key_io.cpp:312` | **nothing** (finding 3) |
| F8 | version 2 record read without `pq3` | `src/valuepools.h:98` | `pq_forms_tests/value_pool_record_versions`, `:215` |

Each fault ran `test_pq_hooks` (30 cases) and ten suites of `test_bitcoin` (`pq_forms_tests`, `pq_features_tests`,
`pq_standard_tests`, `script_standard_tests`, `pq_address_tests`, `rpc_tests`, `net_tests`, `mempool_tests`,
`pq_multisig_policy_tests`, `pq_shared_policy_tests`).

## What ran

Build by the report's recipe (Ubuntu 24.04, 4 cores, clang 18.1.8 from depends, `libtinfo5` from jammy): it works as written.
Local change, as the report's: a null Sprout path in `src/init.cpp`, `src/test/test_bitcoin.cpp`, `src/gtest/main.cpp`. Reverted; not in this commit.
Sapling parameters joined from the wagyu crates; both sha256 match `zcutil/fetch-params.sh`.

- `test_pq_hooks`: 30 of 30.
- `test_bitcoin --run_test=pq_forms_tests`: 4 of 4.
- `test_bitcoin`: 1047 of 1051 cases in one run, no error. Left out, need the Sprout file: `rpc_wallet_tests/rpc_z_sendmany_internals`,
  `rpc_z_shieldcoinbase_internals`, `rpc_z_mergetoaddress_internals`, `transaction_tests/test_basic_joinsplit_verification`.
- `ycash-gtest`: 251 pass. Left out: `Joinsplit.FullApiTest`, `TransactionBuilder.SaplingToSprout`, `TransactionBuilder.SproutToSproutAndSapling`.
- Functional, 9 of 9 pass: `getrawtransaction_insight_pq`, `value_pools_by_type`, `getcoinbasetemplatefor`, `mempool_reorg`,
  `pq_features_peer_minimum`, `decodescript`, `wallet_pq_address`, `vault_pq_relay`, `pq_shared_blocks`.
- The null-pointer probe of finding 5 over all three unit binaries.
- Report claims confirmed: the build, the counts 30, 4, 1047 and 251, the commit table, the differences table.

## Not verified

- A UBSan build. Finding 5 comes from a probe and from reading, not from the sanitizer.
- The cost of finding 2 was not measured.
- Each commit alone (nit 9). The lock-order build. The two-node comparison and the stored-bytes swap of the report.
- `qa/yellowback-audit.sh`, the four `test_yellowback_*.py` scripts, the rest of the functional tier, CI, macOS, Windows.
- The 73 faults of the report's table that I did not plant again.
- Anything that makes or verifies a JoinSplit.
