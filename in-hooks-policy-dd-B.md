CHANGES NEEDED

Reviewer B. Branch `b7/in-hooks-policy`, head `df8ce07cf8ea5ca3e8e0471ba2f52956bf63c9b5`, base `5554fc191`.
Built and run here: head, base, a fault tree and an ASan/UBSan tree. No blocker. No consensus verdict differs.
Four should findings: the cost of the new `inv` test, a relay change with the switches off, and two groups of rules that no test defends.

## Findings

### 1. should: the `inv` test runs again for every waiting id, peer and pass, with the switches off
- `src/main.cpp:7849-7860`.
- The loop asks `IsPQFormHeldBack` for the whole queue. It does so before the `filterInventoryKnown` test and before the trickle test.
- Three of four ids wait for the trickle turn. They are asked again on every pass, for every peer, under `cs_main` and `mempool.cs`.
- `AnyPQFeatureWaits` is true on every network without the heights, because `PQSharedBuilt()` and `PQMultisigBuilt()` are true. Mainnet has no PQREADY height (`src/chainparams.cpp:143-145`), so it pays this cost now.
- The cost grows with the inputs: one lookup and one `CTxOut` copy each, then the opcode scan.
- Live nodes, regtest, first use still ahead, 40 peers, input: 4 transactions of 4000 inputs that spend `OP_TRUE` coins (about 164 KB each). The two nodes ran side by side.

| | base | head |
|---|---|---|
| CPU in the 25 s after the last send | 0.30 s | 3.45 s |
| `getblockchaininfo`, p95 | 4.3 ms | 46.7 ms |
| `getblockchaininfo`, max | 6.7 ms | 94.9 ms |

- With the features usable at that height both nodes used 0.3 s. So the test itself is the cost.
- Unit measurement, 20 peers, one pass over the waiting queues:

| Queue | base | head |
|---|---|---|
| 8 transactions of 6500 P2PKH inputs | 0.02 to 0.03 ms | 182 to 255 ms |
| 3000 transactions of 2 inputs | 13 ms | 47 to 58 ms |

- The report says of this cost: "Argued from the code, not measured".
- Possible fix: ask only for an id that is about to go out (known and trickle tests first), or keep the answer per transaction and height. Keep the lock order of `df8ce07cf`.

### 2. should: relay decisions differ from the base with the switches off
- `src/main.cpp:6481-6493`, `:7343`, `:7894`.
- `IsPQFormHeldBack` depends on `PQMultisigBuilt()` and `PQSharedBuilt()`, which are true. It does not ask `PQMultisigFormsBuilt()`.
- Input: regtest, PQREADY 103, Falcon on, `-pqfeaturesuseheight=112`. Send a valid Falcon multisig spend at tip 111, then `invalidateblock` back to tip 108. The spend stays in the pool.

| | base | head |
|---|---|---|
| peers told of it by `mempool` | 39 of 39 | 0 of 40 |
| `getdata` x50 from each peer | 1950 of 1950 sent | 0 of 2000 sent |

- (One of 40 mininodes did not connect to the base node. The plain spend beside it was served to every connected peer on both.)
- This is what `167545af4` says it does, and it looks right. But the report and the pull request text say "no behaviour change" and "The node answers as its parent commit does". That is not true for relay.
- Fix: state the change in the pull request text, or put the test behind a switch.

### 3. should: no test defends these rules of the `inv` test
- `src/main.cpp:7855-7895`. `held_back_transaction_is_not_announced` calls `SendMessages` with `fSendTrickle = true` only, and with a new `CNode` for each height.
- Fault 17: a held-back id goes out on a pass without trickle, which sends 1/4 of the ids at once. Not caught. This is most passes of a node with several peers.
- Fault 14: a held-back id is put in `filterInventoryKnown`, so that peer is never told of it later. Not caught.
- Fault 15: a held-back id stays in `vInventoryToSend` for good. Not caught. The report says such an id is dropped.
- Fix: a pass with `fSendTrickle = false` over enough ids, a look at `vInventoryToSend` after a pass, and the same peer again once the height is reached.

### 4. should: no test defends these rules of the forms
Each one matters only once the switch is on. The code itself reads right in all of them; only the tests are missing.
- `src/script/standard.cpp:362-368`: the first byte must be 0x20 (fault 4). Input: `1f <32 bytes> 52 c3`. The test has only a 34-byte script for a wrong length.
- `src/script/script.cpp:262`: exactly 35 bytes for the index type (fault 32). Input: `20 <hash> 52 c3 61`. `address_index_type` has no near-miss script.
- `src/key_io.cpp:66`: the length of the payload (fault 8) and the last version byte (fault 9). Inputs: Base58Check of `4c5584` and 33 bytes, and of `4c5585` and 32 bytes.
- `src/script/standard.h:74-79`: `==` and `<` must read the hash (faults 5 and 6). With fault 6 two multisig addresses are one key of `mapAddressBook`.
- `src/policy/policy.cpp:290`: a scriptSig that `EvalScript` refuses is not standard (fault 23). Input: a `scriptSig` that ends in a cut push.
- `src/valuepools.cpp:589`: `valueDelta` of `pq_multisig` (fault 27). Only `chainValueZat` is read.

### 5. nit, older than this branch: `memory_cleanse(null, 0)`
The call behind the failed UBSan job of the twin. UBSan here says `support/cleanse.cpp:20:17: null pointer passed as argument 1`. Shown by running, one process for each call:

| Caller | Line | Input |
|---|---|---|
| `KeyIO::DecodeSecret` | `src/key_io.cpp:331` | `"!"`; also `base58_tests/base58_keys_invalid` (`src/test/base58_tests.cpp:192`) |
| `DecodeAny`, from `DecodePaymentAddress`, `DecodeSpendingKey`, `DecodeViewingKey` | `src/key_io.cpp:469` | `"!"` or `""` |
| `KeyIO::DecodeIVK` | `src/key_io.cpp:541` | `""` |

- Cause: when `DecodeBase58` fails early, or the text is no Bech32, `data` never gets memory, so `data.data()` is null.
- Reached by RPC with a bad string: `z_validateaddress "!"`, `importprivkey "!"`.
- `src/pqkey.cpp` is not the source: its vectors have a size or are tested first.
- The base has the same lines. On this line the suites of the pull-request job (`vault_*`, `pq_*`, `yellowback_*`) do not hit it.
- Smallest fix: `if (len == 0) return;` in `memory_cleanse`.

### 6. nit: data written with the switch off, then opened with it on
- The report names this limit and gives it to IN-13. Numbers for that package: a store written by the base, opened with the switch on, then one multisig coin of 0.4 spent.
- `getaddressbalance` says -40000000. The value pools say `"monitored": false`.
- After a reorganisation over the funding blocks both are right again. The verdict and the UTXO set equal the base throughout.

### 7. nit, older than this branch: height 0 in `getaddressutxos` after a disconnect
- `src/main.cpp:3176` writes `undo.nHeight`, which is 0 unless the spend took the last output of its transaction.
- Input: spend 2 of 10 outputs, then `invalidateblock`. The restored rows have `"height": 0`, not 107. Seen for type 4. By reading, the line is the same for every type and unchanged here.

## With the switches off: head against base

- **Unit level, same seed, equal digests in all 20 groups.**
  - 1,500,000 scripts, mostly near misses (length byte, PUSHDATA1, long, short, scheme 1 to 4, neighbour opcodes, flipped bits): `Solver`, `ExtractDestination(s)`, `ScriptSigArgsExpected`, `GetType`, `AddressHash`, pool class and stored record, sigops, dust, `IsMine`, `HolderKey`, `Payee`, `IsPQCoinbaseScript`.
  - 150,000 transactions at three heights and three first-use heights: `IsStandardTx`, `AreInputsStandard`, `GetPQSigOpCount`, `PQFeatureRelayRefusal`.
  - 876,495 address strings on three networks: every second byte after 0x4c, 0x4d, 0x4f, 0x56 and 0x57, the neighbours of the three new versions, all Base58 prefixes, 11 lengths, wrong checksums.
- **Two nodes, not connected, same inputs, two seeds.** 13,524 answers with first use at 116 and 13,669 with none: 0 differences.
  - Outputs: 38 script forms. Spends: each form with several scriptSigs, and pairs with an empty scriptSig. Also blocks that hold such spends, a reorganisation, and a restart with the data directories swapped between the binaries.
  - Left out of the comparison: time, build and size fields, `errors`, `sigops`, and the fields of the two different wallets (`ismine`, `account`, `pubkey`, balance, key pool).
- The one difference found is relay after a reorganisation (finding 2).

## Planted faults

One scratch tree, one fault at a time by an environment variable. With none selected every suite passes.
"hooks" is `test_pq_hooks`, "forms" is `pq_forms_tests`. A fault that neither caught, and fault 25, was also run against 272 more cases of `test_bitcoin`, except 11, 16, 19 and 21.

| # | Fault | Result |
|---|---|---|
| 1 | `GetScriptForPQMultisig` writes OP_3 | caught: hooks, `script_type_and_destination` |
| 2 | type name of the key script | caught: hooks, `script_type_and_destination` |
| 3 | matcher takes a longer script | caught: hooks, `script_type_and_destination` |
| 4 | matcher does not read the length byte | **not caught** |
| 5 | `CPQMultisigID ==` ignores the hash | **not caught** |
| 6 | `CPQMultisigID <` ignores the hash | **not caught** |
| 7 | wrong testnet version byte | caught: hooks, `addresses` |
| 8 | decoder takes a longer payload | **not caught** |
| 9 | decoder ignores the last version byte | **not caught** |
| 10 | pool parent read without a bound on `prevout.n` | caught: hooks, `relay_refusal_without_copies` (access violation) |
| 11 | chain parent: bound only, no spent test | no change: a spent output is the null output |
| 12 | `AnyPQFeatureWaits` leaves out SHARED | caught: hooks, `relay_refusal` |
| 13 | `AnyPQFeatureWaits` leaves out MULTISIG | caught: hooks, `relay_refusal` |
| 14 | held-back id marked as known to the peer | **not caught** |
| 15 | held-back id kept in the queue | **not caught** |
| 16 | `inv` test without the MSG_TX condition | no change: a block hash is not in the pool |
| 17 | held-back id sent on a pass without trickle | **not caught** |
| 18 | expiring-soon test also for the relay store | not caught; not a rule of this branch (the base does not ask it) |
| 19 | `mempool` answer without expiring-soon | caught: `mempool_tx_expiry.py` |
| 20 | `mempool` answer: not asked for a peer with a filter | caught: forms, `held_back_transaction_is_not_announced` |
| 21 | `getdata` without expiring-soon | caught: `mempool_tx_expiry.py` |
| 22 | multisig dust x1, not x3 | caught: hooks, `standard_outputs` |
| 23 | failed `EvalScript` of a multisig scriptSig ignored | **not caught** |
| 24 | role read past the end of the answer | caught: hooks and forms (access violation) |
| 25 | sigops of the scriptSig left out | caught: `pq_script_tests/pq_sigops` |
| 26 | a spent multisig coin stays in the pool | caught: hooks, `value_pool_class` |
| 27 | `valueDelta` shows the total | **not caught** |
| 28 | `z_validateaddress` without `pqscheme` | caught: hooks, `rpc_address_answers` |
| 29 | `policyhash` in reversed byte order | caught: hooks, `rpc_address_answers` |
| 30 | spent-index key not compared | caught: hooks, `rpc_spent_and_block_deltas` |
| 31 | a policy hash that starts with 00 is not indexed | not caught; an artificial fault |
| 32 | index type for a longer script | **not caught** |

32 planted: 17 caught, 2 change nothing, 13 not caught. Eleven of the 13 are in findings 3 and 4.

## What ran

- Build: the recipe of the report works. The tracked files compile. Every binary that ran has the scratch change for the Sprout parameters.
- `test_pq_hooks`: 30 of 30. `pq_forms_tests`: 4 of 4.
- `test_bitcoin`: 1047 of 1047, in three parts. The same 4 cases as in the report were left out (Sprout parameters).
- `ycash-gtest`: 251 of 251. The same 3 were left out.
- ASan and UBSan: `test_pq_hooks` 30, `pq_*` 115, `vault_*` 97, `yellowback_*` 322, `key_tests` 3, `rpc_tests` 9: no report. `base58_tests`: finding 5. `rpc_wallet_z_importexport`: a NaN is cast to int at `src/wallet/wallet.cpp:4872` and `:4873`, not touched by this branch.
- Functional: the 11 scripts of the report pass, and `spentindex.py`. `addressindex.py` fails on head and on base at the same line (377, "Invalid address"): it uses a Zcash `t2` address.
- The empty stubs pass and test nothing: `pq_shared_relay`, `pq_multisig_policy`, `pq_multisig_wallet`, `pq_multisig_sign`, `signrawtransaction_pq_shared`, `pq_index_forms`.
- Switch forced on, beside a base node that gets the same blocks: 174 checks, 1 fails (finding 7).
  - A real 2-of-3 policy is funded and spent. Seven near-miss outputs in the same transaction are not indexed and not in the pool.
  - Index rows, deltas, addresses and the pool are right after a disconnect, a reconnect, a restart, a restart with the switch off and on again, and `-reindex`.
  - The base accepts every block. The UTXO set hash is equal.
- Relay, 40 mininodes: `mempool` and 100 `getdata` ids from each, below first use, at first use, and after the spend was mined. No crash, and the head's answers are as the code says.
- By reading: `Solver` and `ExtractDestination` have no caller in `src/main.cpp`, `src/vault` or `src/yellowback`. `HolderKey` and `Payee::FromScript` compare bytes themselves. No policy hash reaches a consensus rule as a key hash.

## Not verified

- Anything that makes or checks a JoinSplit (no Sprout parameters).
- The relay cost with more than 40 peers, or on a public network. The measurement is regtest on one machine that was also compiling.
- Lock order: read only, no `--enable-debug` build.
- `inv` between two real nodes for a held-back spend: `mempool` and `getdata` only. The unit test covers `inv`.
- Relay with standardness required, macOS, Windows, each commit alone, the functional tests under the sanitizers.
