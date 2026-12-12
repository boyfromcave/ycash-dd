# PQREADY: the upgrade slot before Vault

Status: in development on `upgrade/pqready`. No public network has a PQREADY height of its own; the
branch IDs below are proposed values. This note covers the slot and the gating split in this node.
The coinbase rules that belong to PQREADY are not implemented here. This is the v4.5.0 node line's
copy of the note; ycash6 (ycashd 6.x) carries the same slot, and "What differs from ycash6" below
lists where the two lines are not the same text.

## Order

    ... Canopy  ->  PQREADY  ->  VAULT

`UPGRADE_PQREADY` sits directly before `UPGRADE_VAULT` in `Consensus::UpgradeIndex`
(`src/consensus/params.h`). NU5 and the testnet shadow slot keep their places below it. This line
carries no Yugen slot: `-nuparams=59474e30:<h>` is refused at start-up, as before.

| Upgrade | Branch ID | Carries |
|---|---|---|
| PQREADY | `50515231` (testnet-yb-slow: `ca64035f`) | `OP_CHECKPQSIG` (0xc2) with both schemes, `TX_PQPKH`, `TX_PQCHANNEL`, the post-quantum addresses, the v4-only rule (R-A3; "The v4-only rule" below) |
| Vault | `6d5b7a31` (testnet-yb-slow: `e1f1cc08`) | `OP_CHECKSETSIG`, `OP_CHECKSETDORMANT`, `OP_CHECKSEQUENCEVERIFY` and BIP68, the vault templates, the YED module, price tags, fee payees |

The constants are `PQREADY_BRANCH_ID` and `SLOW_PQREADY_BRANCH_ID` in `src/consensus/upgrades.h`.
The Rust side of this line has no branch-ID table: the chain-history tree (`zcash_history` 0.2) has
one node format, the V1 leaves, and takes the epoch's ID as a number, so a new slot is C++ only. The
slot does need a row in `EquihashUpgradeInfo` (`src/consensus/upgrades.cpp`), which this line keeps
per upgrade: (192, 7), the row of the epoch before it, as Vault's.

FN-DSA-512 (scheme 2) keeps its own height, `pqFalconHeight`: it is admitted from
max(PQREADY height, `pqFalconHeight`), with or without a Vault height.

## Script flags

| Flag | Bit | Set from | Admits |
|---|---|---|---|
| `SCRIPT_VERIFY_PQ` | 13 | PQREADY | `OP_CHECKPQSIG` |
| `SCRIPT_VERIFY_PQ_FALCON` | 12 | PQREADY and `pqFalconHeight` | scheme 2 under `OP_CHECKPQSIG` |
| `SCRIPT_VERIFY_VAULT` | 11 | Vault | `OP_CHECKSETSIG`, `OP_CHECKSETDORMANT` |
| `SCRIPT_VERIFY_CHECKSEQUENCEVERIFY` | 10 | Vault | BIP112 |

`OP_CHECKPQSIG` is a bad opcode without `SCRIPT_VERIFY_PQ`; `SCRIPT_VERIFY_VAULT` does not admit it.
`GetVaultScriptFlags(height)` returns the union for the height, so code that asks it needs no change.
A hand-built flag set that stands for "Vault active" must name all four.

The helper composes the two parts independently: the PQREADY bits from PQREADY's height, the Vault
bits from Vault's. In every schedule a node accepts the Vault bits never appear without
`SCRIPT_VERIFY_PQ`. Were Vault ever active without PQREADY (start-up refuses it, below), CSV and the
set opcodes would stay in step with the other Vault rules (BIP68, the vault state), which read the
Vault height directly, and only `OP_CHECKPQSIG` would be refused. Code that means "Vault is active"
tests `SCRIPT_VERIFY_VAULT`, not a non-zero result.

## The v4-only rule

The post-quantum signatures are defined over the ZIP-243 sighash of v4 transactions only (quantum
spec R-A3, U-26). On this line that needs no rule of its own: there is no v5 transaction type (ZIP 225
is not implemented in the v4.5.0 lineage), so bytes with another version group do not decode, in a
transaction or in a block. The version group this line has beside Sapling's, Overwinter's, is refused
in every epoch since Sapling with

    bad-sapling-tx-version-group-id

(`ContextualCheckTransaction`, `src/main.cpp`), in the PQREADY epoch as before it. ycash6, which has
the v5 type, gives the same reason for a v5 transaction; neither line answers with
`bad-vault-tx-version-group-id`. The unit test `pq_v4_only_from_pqready` asserts both statements at
PQREADY-only heights.

## Schedules

Checked at start-up on every network (`src/init.cpp`):

- Vault requires PQREADY at or below its height. A Vault height with no PQREADY height is refused.
  The release tooling refuses the same schedules before a binary runs (R11 in
  `qa/yellowback-vault-params.py`, applied by `qa/yellowback-release-heights.sh` at every stage).
- PQREADY requires Sapling at or below its height. (ycash6 also refuses PQREADY with NU5 to NU6.2;
  this line has no such rule, for PQREADY as for Vault: it has no v5 type and one history-leaf format.)

**The same height is a schedule.** `CurrentEpoch()` takes the highest active slot, so where PQREADY and
Vault share a height the epoch from that block is Vault's: transactions sign for `6d5b7a31`, the
chain-history tree is the Vault epoch's, and the PQREADY ID is in force at no height. A chain mined
with a Vault height alone is valid, block for block, under PQREADY at that same height. This is the
fast testnet's schedule (both at 510,400). `pqready_same_height.py` run with `PQREADY_BASE_YCASHD`
set to a binary from before the split mines the chain with that binary and reindexes it with this one.
That run was made once, with a ycashd built from the commit before the split (`2cb8e5ee6`), and its
chain is kept: `pqready_presplit_chain.py` replays it in CI ("The recorded chain" below). A PQREADY
height below an existing chain's Vault height is not a schedule for that chain: it opens an epoch
those blocks were not mined under (the recorded chain is refused at the second block of such an
epoch, `bad-heartwood-root-in-block`).

**One after the other.** With PQREADY at `h` and Vault at `h' > h`, blocks `h` to `h' - 1` are an
epoch of their own under `50515231`. A signature made for one epoch is refused in the next
(`old-consensus-branch-id`). A signer reads the ID to use from `getblockchaininfo`'s
`consensus.nextblock`. Leave more than three blocks between two activation heights: the wallet caps
a transaction's expiry below the next activation and the mempool refuses a transaction within three
blocks of its expiry.

**A vault-shaped output before Vault.** An output with the V template's bytes created in the PQREADY
epoch is a plain script there, as before Vault on any chain: no template rule and no set state apply.
Its OWNER branch (`OP_CHECKLOCKTIMEVERIFY`, `OP_CHECKPQSIG`) spends with the owner's signature for
the PQREADY branch ID, which it could not before the split, and its APP branch
(`OP_CHECKLOCKTIMEVERIFY` alone) spends with no signature at all, as it always could before Vault;
UNLOCK and OWNER-RELEASED are bad opcodes (0xc0, 0xc1). From the Vault block every branch of such an
output is refused, in the mempool and in a block, with `bad-txns-vault-preactivation` (the
activation floor, `src/vault/state.cpp`): what was not spent in the PQREADY epoch stays unspent.
Nothing is to be locked in a vault before Vault is active. `pqready_vault_reorg.py` asserts all of it.

The same holds for an output with the intent (I) template's bytes. Below Vault its RELEASE branch
(`<delay> OP_CHECKSEQUENCEVERIFY`) is `<delay> OP_NOP3`: a block may hold a spend of it with no
signature and no relative lock, as before the split and before Vault on any chain (relay policy
refuses the spend as a discouraged NOP, so it takes a miner). The split does not widen it: CANCEL
(`OP_CHECKSETSIG`) and the third branch (`OP_CHECKSETDORMANT`) stay bad opcodes until Vault, and from
the Vault block the activation floor refuses every branch of an intent-shaped output made earlier.

## Regtest

    -nuparams=50515231:<h>                          PQREADY alone
    -nuparams=50515231:<h> -nuparams=6d5b7a31:<h'>  PQREADY, then Vault (h <= h')
    -nuparams=6d5b7a31:<h>                          Vault; PQREADY is implied at <h>

The last form is regtest's only (the `-nuparams` path): a Vault height with no PQREADY height implies
PQREADY at the same height, so command lines and harness files written before the split keep their
meaning. Compiled chain parameters get no such help. `-nuparams=50515231:-1` is "no height", the
stock way to leave a slot off, so beside a Vault height it switches nothing off: PQREADY is implied
at Vault's height.

## RPC

`getblockchaininfo.upgrades` gains the `50515231` entry (`PQReady`) wherever PQREADY has a height. `getnewaddress pq`, payments to
and from post-quantum addresses and a `pq` payout in `getcoinbasetemplatefor` are available from
PQREADY; their refusals say "the PQREADY upgrade" where they said "the vault upgrade". `vault_*`,
`set_*` and `yed_*` are unchanged and stay on Vault. Relay parks an orphan of up to 99,999 bytes (an
SLH-DSA spend) from PQREADY, where it did from Vault (`AddOrphanTx`, `src/main.cpp`; this line only:
ycash6's bound does not depend on the height).

`yed_getparams` reports `falconActive` and `falconHeight` from the YED module's mirror, which is
max(Vault height, `pqFalconHeight`). In a PQREADY epoch below Vault it therefore says Falcon is not
active while `getnewaddress pq` and `yed_getnewaddress` already hand out Falcon addresses, which
consensus accepts there. No rule reads the mirror below Vault; a client that needs the consensus
answer in that epoch reads the PQREADY height from `getblockchaininfo`.

## Tests

`qa/rpc-tests/pqready_same_height.py`, `qa/rpc-tests/pqready_presplit_chain.py`,
`qa/rpc-tests/pqready_then_vault.py` (`--gap=10`, `--gap=1`),
`qa/rpc-tests/vault_pq_reorg.py --pqready-only`, `qa/rpc-tests/pqready_vault_reorg.py` (reorgs across
both boundaries, the vault-shaped and the intent-shaped output, `-reindex`); gtest `PQReadyUpgrade.*`
(the slot, the epoch walk, `EquihashRows`: the per-upgrade table and what main, the fast testnet and
regtest read in a PQREADY-only epoch, `ScheduleRules`: the start-up rules on compiled parameters, a
Vault height with no PQREADY height among them); `qa/test_yellowback_vault_params.py` and
`qa/test_yellowback_release_heights.py` (R11);
`pq_script_tests` (`pqready_flags_by_height`, `pq_v4_only_from_pqready`), `pq_channel_tests`
(`pq_standardness_from_pqready`), `vault_policy_tests` (`templates_not_standard_at_pqready_only`),
`DoS_tests` (`DoS_pq_sized_orphans`: the orphan bound follows PQREADY).

Blocks refused by ycashd, built in Python and given to `submitblock` (`pqready_then_vault.py`,
both gaps): a `TX_PQPKH` spend in the last block before PQREADY; a spend that executes
`OP_CHECKSETDORMANT` and a spend signed for Vault's ID in a block of the PQREADY epoch; an
`OP_CHECKSEQUENCEVERIFY` spend with a final nSequence in the Vault block.
For a script failure `submitblock` says `rejected` and the node names no script error (the checks run
in the script-check queue); the test asserts that the block is marked invalid and that the mempool
refuses the same transaction with the script error.

### The recorded chain

`qa/rpc-tests/golden/pqready_presplit_chain.json.gz` is the chain of `pqready_same_height.py`'s first
step as a ycashd from before the split mined it (218 blocks, Vault at 200: a set, vaults with an
SLH-DSA owner, an owner spend, a `TX_PQPKH` payment and its spend), with that binary's answers at the
tip: block hashes, the UTXO set hash, the vault and set state, the branch ID in force.
`pqready_presplit_chain.py` gives the blocks to three nodes of this binary with `submitblock`. With the
recorded arguments (a Vault height alone) and with PQREADY and Vault both named at 200, every block
is accepted and the answers are the old binary's. With PQREADY at 190 the chain is refused at block
191, which shows the replay can tell the schedules apart. No second binary is built in CI.
`qa/rpc-tests/test_framework/presplit_chain.py` records and reads the fixture and names no node line:
ycash6 records its own chain with its own pre-split binary (the two lines' regtest parameters
differ) and reads it with the same module. The fixture is re-recorded only when the harness chain
changes deliberately (the command is in the test's header), always with the pre-split binary.

In CI (`.github/workflows/yellowback-tests.yml`, the push tier's functional shards):
`pqready_same_height`, `pqready_presplit_chain`, `pqready_then_vault` (gap 10) and `pqready_vault_reorg` are in
`YELLOWBACK_SCRIPTS`; `pqready_then_vault.py --gap=1` and `vault_pq_reorg.py --pqready-only` are the
`YELLOWBACK_PQREADY_GAP1` and `YELLOWBACK_PQREADY_ONLY` entries, run by the last shard. All six are
registered in `qa/pull-tester/rpc-tests.py`, and `qa/yellowback-audit.sh` checks the wiring.

The cross-line leg of `qa/yellowback-audit.sh` compares `upgrade/pqready` with ycash6's branch of
the same name. That branch is cut from ycash6's Yugen line, which this line never carries, so the
leg reads it with ycash6's `qa/yugen/cross-line-delta.patch` reverted, as ycash6's own leg reads
itself. A pull request into `upgrade/pqready` compares with the other line's branch of the pull
request's own name while that one is open (the pair lands together), else with its `upgrade/pqready`.

Not tested: a sync of the fast testnet through 510,400 with this binary; a restart under a changed
PQREADY height without `-reindex` (the rewind path); the two lines' binaries on one two-epoch chain.
The start-up refusal of a compiled schedule with a Vault height and no PQREADY height cannot be
reached on regtest (`-nuparams` implies PQREADY), so it is tested as a function: the two rules are
`PQReadyScheduleError` (`src/init.cpp`), which `AppInit2` calls and `PQReadyUpgrade.ScheduleRules`
exercises with compiled parameters.

## What differs from ycash6

The slot is one change on both C++ lines (the shared-defect rule). The rules, the flags, the
branch IDs, the heights, the start-up texts and the RPC texts are the same. Not the same:

| | ycash6 | here |
|---|---|---|
| Rust | `BranchId::PqReady` in librustzcash6; the history tree picks V1 by branch ID | no Rust change; one leaf format |
| Equihash | inherited from the epoch before | a row in `EquihashUpgradeInfo` |
| `-nuparams` | every slot back-fills the ones below it, PQREADY, Vault and Shadow excepted | no back-fill at all |
| NU5 to NU6.2 with PQREADY | refused at start-up | no rule (no v5 type); only NU5 exists |
| The v4-only rule | `ContextualCheckTransaction` names it under `nu5Active` (unreachable) | no v5 type to refuse |
| Yugen | the slot after Vault | refused by ID at start-up |
| The miner's post-quantum recheck | `TemplateRun`, where Vault is active | every candidate through `ContextualCheckInputs` at the template height's flags, in every epoch |
| The orphan size bound | fixed | 99,999 bytes from PQREADY |
| `pqready_mixed.py` (one chain shared with a koganyd) | by hand | not carried: this line has no kogany harness |
| `z_sendmany` in the tests | with a privacy policy | without (v4.5.0 has none) |
| `pqready_vault_reorg.py` | waits for the mempools to agree first, as here (below) | the same |
| The start-up schedule rules | inline in `AppInit2` | `PQReadyScheduleError`, called by `AppInit2` (the same rules and texts; a function so the compiled case has a unit test) |
| The recorded pre-split chain | not recorded yet (the module and the test are line-neutral) | `golden/pqready_presplit_chain.json.gz` |

A node that is handed a transaction signed for a later epoch than its next block's fails the script
(the ID is not the previous epoch's, so it is not `old-consensus-branch-id`), scores the peer 100 and
drops the connection. That is the rule at every branch-ID boundary, on both lines, and the split adds
one boundary. `pqready_vault_reorg.py` steps two nodes back across it one after the other, and this
line relays a transaction at once, so without the wait about one run in three lost its connection.
The race is a property of both lines (ycash6 only meets it less often), so ycash6's copy of the test
carries the same wait.

The module's Falcon mirror (`PQFalconHeightOf`, `src/yellowback/index.{h,cpp}`) keeps its code:
max(Vault height, `pqFalconHeight`). Its comments now say what the split made true: it equals
`::IsPQFalconActive` from the Vault height on, and below it the mirror is the later, stricter one.
Both files are cross-line shims whose hashes are pinned in `qa/yellowback-cross-line.manifest`, so
the same text moves on ycash6 in the same change set.

## Note: the four-part check of the schedule rules

`init.cpp` is outside the review gate's directories, but the start-up schedule rules decide which
schedules exist, so their four-part check is recorded here as well as in the commit.

DigiByte activates DigiDollar as one deployment, `DEPLOYMENT_DIGIDOLLAR` in
`src/consensus/params.h` (v9.26.5), using BIP9 versionbits (bit 23, `src/versionbits.cpp`), buried
afterwards as `DigiDollarHeight`: a deployment has its own bit and signalling window, and no start-up
rule orders one deployment against another. The Ycash equivalent is a height-gated network upgrade with a
branch ID, checked once at start-up in `src/init.cpp`, which lacks versionbits. So the adaptation is
a start-up check beside the one Vault already has (Vault requires Sapling at or below its height):
Vault requires PQREADY at or below its height and PQREADY requires Sapling at or below its height.
(ycash6 adds: PQREADY is not scheduled with NU5 to NU6.2; see "What differs from ycash6".)

In-tier answer: no opcode, template, transaction field or state; a refusal to start, on the lowest
rung there is. Enforcing the order inside validation instead would add a consensus path for a
schedule no network has. Given up: the order is not re-checked after start-up, so
`GetVaultScriptFlags` composes its two parts independently instead of relying on it.
