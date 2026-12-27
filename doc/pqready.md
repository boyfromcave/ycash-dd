# PQREADY: the upgrade slot before Vault

Status: in development on `upgrade/pqready`. No public network has a PQREADY height of its own; the
branch IDs below are proposed values. This note covers the slot and the gating split in this node.
The coinbase rule that belongs to PQREADY is "The coinbase rule" below. This is the v4.5.0 node line's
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

## The coinbase rule

Mining rewards move to post-quantum addresses in two steps, each at a height of its own per network
(PQREADY plan PQ-D3..PQ-D6, PQ-D11..PQ-D13, PQ-D22; the decision record
`docs/plans/pqready/decision-coinbase-to-pq-2026-12-12.md`). The heights are consensus parameters,
`nPQCoinbaseHeight` and `nPQCoinbaseOnlyHeight` (`src/consensus/params.h`), not upgrades: no branch
ID, no epoch. **Only the fast testnet has them** (step 1 at 527,008, step 2 at 535,072); mainnet
and the slow and legacy testnets have neither. A network with no step 2 height never
enforces step 2. The span between the two is the grace period.

**A coinbase-eligible post-quantum script** (`IsPQCoinbaseScript`, `src/main.cpp`) is one of a short
explicit list of shapes. The list has one entry, `TX_PQPKH`: exactly 35 bytes,
`0x20 <keyHash:32> OP_n OP_CHECKPQSIG`, where `n` is a scheme the registry knows
(`pq::IsKnownScheme`, `src/crypto/pq/scheme.h`). The predicate also takes the height, for Bonsai (scheme 3) on the
other node lines; here scheme 3 is never eligible. A new shape is added to the list by the
upgrade that brings it (the scheme byte is `OP_1..OP_16`, so a scheme number above 16 would be a new
shape too). The shape is known in three places: this predicate, `Solver` (`TX_PQPKH`,
`src/script/standard.cpp`) and the value-pool classifier (`src/valuepools.cpp`), the last two with
the literals `OP_1 | OP_2`. They agree today; a third scheme moves all three, and
`pq_coinbase_predicate_agrees_with_solver_and_pools` fails until it does.

**A scheme that is registered and not active.** The predicate does not ask whether the scheme is
active; a rule of its own does (`IsPQCoinbaseSchemeInactive`): scheme 0x01 (SLH-DSA-SHA2-128s) is
active from PQREADY, scheme 0x02 (FN-DSA-512) from `pqFalconHeight`, and a scheme registered later
is inactive until that function names its height. From step 1 a coinbase output that carries value
may not pay a coinbase-eligible script whose scheme is not active at the block's height
(`bad-cb-pq-scheme-inactive`): nothing could spend the coin until the scheme is admitted, and on a
network that never admits it, ever. Before step 1 nothing changes: such an output is valid, as it
has been since PQREADY, and the node's own miner and `getcoinbasetemplatefor` do not make one. The
exemption (the table's last column) is unchanged: it asks the spend's height and the coin's script,
and the script check of the spend asks the scheme, so a coin of an inactive scheme mined before
step 1 is spent only once its scheme is active, and then to any output.

| | Coinbase outputs | Spending a coinbase output where coinbase must be shielded |
|---|---|---|
| before step 1 | as before: any script, Sapling from Heartwood | no transparent output (`bad-txns-coinbase-spend-has-transparent-outputs`), whatever the coin's script |
| from step 1 (the grace period) | legacy, Sapling and post-quantum coinbases are all valid, but no output of value pays a post-quantum script whose scheme is not active at the block's height: `bad-cb-pq-scheme-inactive` | an input that spends a coinbase-eligible post-quantum output is exempt; every other coinbase input keeps the rule, so one legacy and one post-quantum coinbase input with a transparent output is refused |
| from step 2 | no Sapling output: `bad-cb-pq-only-shielded-output` (ycash6 refuses an Orchard bundle under the same reason; this line has no Orchard); the scheme rule of step 1: `bad-cb-pq-scheme-inactive`; every output with a value other than zero pays a coinbase-eligible post-quantum script: `bad-cb-pq-only-output-not-pq`. An output of value zero (a data output) is not examined | no coinbase coin is under the rule, whenever it was mined |

Maturity (100 blocks, `bad-txns-premature-spend-of-coinbase`) is unchanged throughout. The
exemption is decided by the height of the spend and the script of the coin, never by the coin's
height: a post-quantum coinbase mined before step 1 is free from step 1. This is decided (PQ-D18,
the lead architect, 2026-12-12): the exemption is keyed on the spend's height, so every post-quantum
coinbase coin is exempt from step 1, the ones a pool was paid before it (on the testnets, since
PQREADY) included, and no coin's rule depends on which side of a height it was mined. Shielding a
coinbase stays valid at every height.

### Cross-line contract

The consensus rule as every node line implements it (both ycashd lines and koganyd), word for word.
`A` is the step 1 height, `B` the step 2 height, `h` the height of the block; a height that is not
set is never reached.

**Definitions.**

- *PQ key-hash script*: a script of exactly 35 bytes, `0x20 <32 bytes> OP_n 0xc2`, where `OP_n` is
  one of `OP_1..OP_16` (`0x51..0x60`) and `n` is a scheme of the registry (today 1 and 2).
- *Scheme `n` is active at `h`*: `n = 1` (SLH-DSA-SHA2-128s): PQREADY is active at `h`. `n = 2`
  (FN-DSA-512): PQREADY is active at `h` and the network has a Falcon height `F` with `h >= F`. Any
  other registered scheme: not active.
- *Step 1 is active at `h`*: PQREADY is active at `h`, `A` is set and `h >= A`. *Step 2 is active
  at `h`*: `B` is set and `h >= B`.
- *An output carries value*: its value is not zero.

**The coinbase of a block at height `h`** (a contextual transaction check; it is not repeated when
the block connects, and like every such check it is skipped below the last checkpoint during
initial download), in this order, the first failure giving the reason:

1. Step 2 active, and the coinbase has a Sapling output or an Orchard bundle:
   `bad-cb-pq-only-shielded-output`.
2. Step 1 active, and some output, taken in order, carries value and pays a PQ key-hash script
   whose scheme is not active at `h`: `bad-cb-pq-scheme-inactive`.
3. Step 2 active, and some output, taken in order, carries value and does not pay a PQ key-hash
   script: `bad-cb-pq-only-output-not-pq`.

Check 2 runs over every output before check 3 runs over any, so a coinbase with a P2PKH output and
an inactive-scheme output, in either order, is refused with `bad-cb-pq-scheme-inactive`. Every
failure is a consensus failure of the block (DoS 100). Before step 1 none of the three applies: a
coinbase may pay a PQ key-hash script of an inactive scheme, as it could since PQREADY.

**Known differences in reject reason (both nodes refuse the block).** The order above holds among
the three checks. Against the block's other rules, ycashd and koganyd can name different reasons
(as on ycash6, whose `doc/pqready.md` keeps the same list):

- A block whose coinbase breaks this rule and that also breaks a rule ycashd checks earlier: a
  `CheckBlock` / `CheckTransaction` rule for any of its transactions (`bad-txns-inputs-duplicate`,
  `bad-cb-length`, `bad-blk-sigops`, `bad-blk-length`, ...) or the coinbase's version and expiry
  tests. ycashd names the earlier rule; koganyd names this one.
- A coinbase with a wrong height in its scriptSig that also breaks this rule: koganyd names the
  height rule (it needs the height to choose this rule); ycashd checks the height afterwards
  (`ContextualCheckBlock` runs `ContextualCheckTransaction` over the block's transactions before
  `bad-cb-height`) and names this rule.

From step 1, a coinbase with a Sapling output that does not decrypt and a breach of this rule gives
`bad-cb-output-desc-invalid-ct` on both. ycash6's third difference (an Orchard bundle at step 2) does
not arise on this line: v4.5.0 has no Orchard and no v5 transaction. Nor does ycash6's known
difference in mempool policy, which concerns Yugen bundles: this line has no Yugen.

**A transaction in a block at height `h` that spends a coinbase output** (on a network where
coinbase must be shielded) and has a transparent output is refused with
`bad-txns-coinbase-spend-has-transparent-outputs` unless, for every coinbase output it spends:
step 2 is active at `h`, or step 1 is active at `h` and the spent output's script is a PQ key-hash
script. The scheme's activity is not part of this test (the script check of the spend refuses an
inactive scheme: `OP_CHECKPQSIG scheme unknown or not active`), nor is the height the coin was
mined at. Maturity is tested first and is unchanged. The mempool applies the same test at the next
block's height, and after a reorg removes, with their descendants, the transactions that no longer
pass it.

**Schedules a node refuses to start with:** `A` set without PQREADY, or below it; `B` set without
`A`, or `B <= A`; `B` below the end of the development-fund mandate; `B` at a height where the
Ycash upgrade is not active and the founders' reward is still required. No rule ties `A` or `B` to
a scheme's height: scheme 1 is active wherever step 1 is, so a valid coinbase always exists.

**Policy that follows the rule** (not consensus; each line words its own messages): the node's own
coinbase never pays a PQ key-hash script of a scheme that is not active at its height (the miner
address, `getcoinbasetemplatefor`; before step 1 too); from step 1 a Yugen bundle with such a payee script is not accepted to the mempool nor selected for a template, and from step 2 the same for a
payee script that is not a PQ key-hash script. **After every tip change** (a block connected, or
disconnected in a reorg) the mempool removes, with its descendants, every Yugen bundle that this test
refuses at the new next height, so that its nullifiers are free for a corrected bundle over the same
transfers: a bundle accepted below step 2 with a payee that is not a PQ key-hash script is removed
when the tip reaches `B - 1` (the next block is `B`), and one with a payee of scheme `n` is removed
when a reorg leaves `n` inactive at the next height. A reorg that takes the next height below `B`
removes nothing for this test (it refuses less there), and nothing removed is kept aside: the bundle
is accepted again when it is sent again. The test reads each script of the bundle's payee table,
paid or not; for a payee table that does not decode in full each line may judge what it could read
(ycashd applies the test to the scripts it can read and refuses a truncated last one), and either way
consensus refuses such a bundle later. kogany applies the same removal on its mempool's tip-change
path.

### What step 2 binds

Step 2 has no exception (PQ-D11, PQ-D12). What it binds, and what this node does about each:

- **The miner's payout.** `-mineraddress` takes a post-quantum address on a network with a PQREADY
  height, and a template pays it from PQREADY's height only: below it every template is refused by
  name (`pq-coinbase-miner-address: the post-quantum -mineraddress is paid from height <h0> ...`), so
  a node or pool that set one earlier builds no block until PQREADY, and the node logs a start-up
  warning naming the height. An operator sets it at or after PQREADY's height and before step 2, in
  practice during the grace period, with no window to hit (start-up allows `B = A + 1`). Before step 1 its reward must be shielded like
  any coinbase, and the wallet does that: `z_shieldcoinbase <the address> <a Sapling address>`
  (`wallet_pq_shieldcoinbase.py`, `pqready_mining_live.py`); from step 1 it is spent with
  `z_sendmany` to any recipient. Only an address of an active scheme is paid: an FN-DSA-512
  `-mineraddress` is refused at start-up on a network with no Falcon height, and by the template
  below that height (the node starts with a warning that names the height). From step 2 a template is built only for a post-quantum address. Otherwise
  `getblocktemplate`, `generate` and the built-in miner answer `pq-coinbase-miner-address: ...` with
  the height, and a node whose next block is under step 2 refuses to start with a `-mineraddress`
  that is not post-quantum; the template refusal says what to set (`getnewaddress pq`,
  `mineraddress=<that address>`, `minetolocalwallet=0` for another wallet's address, restart). A
  node started below step 2 with such a `-mineraddress` starts, and logs one warning line that names
  the height. A node with a wallet and no `-mineraddress` needs nothing set and no restart: below
  step 2 it mines to the wallet's P2PKH address as before (through the whole grace period), and
  where the next block is under step 2 the wallet mines to a post-quantum address of its own
  (`CWallet::GetAddressForMining`): FN-DSA-512 where Falcon is active at that height, else
  SLH-DSA-SHA2-128s; made once, kept in the address book under the purpose `mining`, the same after a
  restart, and named in one log line when it is made (`Mining: ... this wallet now mines to its new
  post-quantum address <a>`). Where Falcon becomes active above step 2 the wallet makes its FN-DSA-512
  key at that height: a second mining address, with its own log line. The address in hand is resolved
  again per template where the next block cannot pay it (`RefreshMinerAddress`, `src/miner.cpp`): by
  the built-in miner's loop, by each block of `generate <n>`, and by a `getblocktemplate` long poll
  when it wakes, so a miner that was running below the height keeps running above it. Where a
  template is refused (the wallet locked at step 2, a post-quantum `-mineraddress` below its height)
  the built-in miner (`-gen`) does not stop: it logs the refusal once (`ZcashMiner: waiting:
  pq-coinbase-miner-address: ...`), tries again every second, and mines on once the wallet is
  unlocked or the height is reached (`ZcashMiner: the mining address is accepted again`). Its reward is spent with `z_sendmany` from
  that address. The tag's payout default follows `-mineraddress` only, so a pool that quotes sets
  one. A wallet that cannot make the key is refused by name: an encrypted wallet that is locked when
  the first block under step 2 is built (the key cannot be made before that block is next; unlock
  the wallet once then, with `walletpassphrase`, and it may be locked again: the address is kept; the
  refusal names this first), or one with no seed. A
  locked wallet whose key pool is empty answers `Keypool ran out` first, as it always did. A node
  with no wallet and no `-mineraddress` answers `No miner address available (mining requires a
  wallet or -mineraddress)` as before; with `-disablewallet` a `-mineraddress` also needs
  `-minetolocalwallet=0` (stock).
- **The development fund.** The mandate's output pays a P2SH script, so start-up refuses a step 2
  height below the end of the mandate (`GetYdfMandateEndHeight`). After the mandate nothing in
  consensus reads the fund output; the node's own coinbase adds it only under `-ydf=<n>`, and from
  step 2 leaves it out, with a log line where the block at that height is built (the fund has no post-quantum address; `getcoinbasetemplatefor` then says
  `"fund": 0`, `"fundrule": "none"`). A block whose coinbase pays the fund's legacy script any value
  is refused like any other.
- **Yugen prover pay** is ycash6's (the record run is coinbase outputs there). This line has no Yugen:
  the policy paragraph of the contract above that names Yugen bundles has nothing to act on here.
- **The Yellowback price tag** is in the coinbase scriptSig, not in an output, and is not touched. A
  post-quantum `-mineraddress` is the tag's payout default as a P2PKH one is (a v2 tag).
- **Sapling coinbase** ends at step 2.

The transparent value pools (`transparentPools`, `src/valuepools.cpp`) class an output by its
script, coinbase or not, and need no change: a post-quantum coinbase output was already counted as
`transparent_pq`.

A reorg to below either height puts the old rule back, and the mempool follows
(`CTxMemPool::removeForReorg`, run with the new tip's next height after every disconnect:
`ActivateBestChainStep` and `InvalidateBlock` in `src/main.cpp`). A transaction that spends a
coinbase coin to a transparent output and is no longer waived at that height is removed with its
descendants: a spend of a post-quantum coinbase below step 1, a spend of any coinbase below step 2.
That holds for a transaction that was only in the mempool and for one from a disconnected block
(`DisconnectTip` offers those to the mempool again first). Nothing is kept
aside: when the chain passes the height again a removed transaction is not in the mempool until it
is sent again, and it is accepted then. Going up, nothing is evicted at either height (ycash6 also
removes a Yugen bundle whose payee is not post-quantum when the next block is under step 2; this
line has no Yugen).

**Start-up, on every network** (`src/init.cpp`): step 1 at or above PQREADY's height, and not
without one; step 2 strictly above step 1, and not without one; step 2 not below the end of the
development-fund mandate; step 2 not at a height where the Ycash upgrade is not active and the
founders' reward is still required (`The post-quantum-only coinbase height (step 2) must not be at
a height that still requires the founders' reward (before the Ycash upgrade)`; regtest without the
Ycash upgrade is the one place it can happen). In each of the last two cases no coinbase could meet
both rules.

**Changed heights.** The two heights are no upgrades, so a node gets none of what an upgrade's
height gets: no branch ID in the block index, and no rewind at start-up when the height moves. The
step 2 check runs when a block is accepted and is not repeated when it connects, so a node
restarted with other heights would keep, without a word, blocks that the new heights refuse (or
refuse to build on blocks the old ones accepted). A guard closes that; it is not a consensus rule.
The block tree records the two heights the chain was validated under (`CBlockTreeDB`, the flag
`pqcoinbaseheights`; no record reads as "neither height"). At start-up, where a height differs
from the record and the node holds a block at or above the smaller of the old and the new value of
that height (its tip, or a block it has accepted beyond or beside it), the node refuses to start:

    The heights of the post-quantum coinbase rule have changed (step 1: <h>, was <h>; step 2: <h>,
    was <h>) and this node's chain (height <n>) has blocks validated under the old ones. You need to
    rebuild the database using -reindex

With `-reindex` every block is validated again under the new heights, which are then recorded; the
chain may end below where it was. A change that touches no block the node holds is accepted and
recorded. `-reindex-chainstate` is not enough (it does not repeat the acceptance checks) and is
refused the same way. **For a release: both heights are set above the tip of every deployed node**,
as an upgrade's height is; a node that is past a new height when it first runs the release stops
with the message above.

The guard counts the tip and the blocks the node holds data for, not blocks it refused. A block
refused under the old step 2 height is marked failed in the block index and not stored, so moving
step 2 above it passes the guard (where the tip is below both heights) and the block stays marked
failed: the node does not follow that chain, now valid, until `reconsiderblock <hash>` or
`-reindex`. Likewise a datadir whose record is the older two-height form (written only by earlier
builds of this branch, regtest and development) has no Falcon height to compare, so a Falcon height
changed at that restart is not detected and is recorded as is.

The record also holds the height from which Falcon (scheme 2) is active, `max(F, PQREADY)`, which
check 2 reads: a change of it is refused the same way where the node holds a block at or above both
the smaller of its old and new value and step 1 (the message names `Falcon: <h>, was <h>`). A record
written by an earlier build of this rule, with the two step heights only, is read with Falcon "not
recorded" (no comparison) and completed at that start.

A datadir from a release without the guard has no record. On a network with neither step height
(every public network today) it starts as before and nothing is written. Where a step height is set
and the node holds a block at or above it, it refuses to start: `This node's block database has no
record of the heights of the post-quantum coinbase rule (it was written by a release without the
rule), and its chain (height <n>) reaches them (step 1: <h>; step 2: <h>), so its blocks there were
not validated under the rule. You need to rebuild the database using -reindex`. On regtest step 1
defaults to PQREADY's height, so a developer datadir made before the guard with its chain above
PQREADY is refused this way.

**What the guard does not see: a downgrade.** A release without the rule ignores the record. A node
run with such a release past a step height, and started again with this one, finds the record
unchanged and keeps, with no message, the blocks the older release accepted without the rule. After
running a release without the rule past step 1 (or past a changed height), start this one with
`-reindex`. Only the fast testnet has step heights (527,008 and 535,072), and every node there must
run this release before step 1, so no deployed node should be in that state.

**A constraint on closing Sapling to deposits.** Until step 2 a legacy coinbase coin can only move
into a shielded pool, and that pool is Sapling (on ycash6 too: Yugen refuses coinbase coins as
deposit inputs). If Sapling stopped taking deposits before step 2, or on a network with no
step 2 height, legacy transparent coinbase would have no valid spend until step 2. The schedule
rule for that work, already the decided order: **Sapling's no-deposit height (called withdraw-only
up to 6.25.0-beta6) is not below the step 2 height, and requires one.** No code enforces it yet; the
no-deposit change is ycash6's (it comes with Yugen) and adds the start-up refusal beside the ones
above.

**The wallet.** Before step 1 a post-quantum address's mature coinbase is shielded with
`z_shieldcoinbase` from that address (or `z_sendmany` to shielded recipients with no change). From
step 1 `z_sendmany` from a post-quantum address spends its mature coinbase as
any other coin (transparent recipients, change). The vault RPCs' funding and the "left out" notes
of `sendtoaddress` follow the same per-coin test. From step 2 `sendtoaddress` selects legacy
coinbase where it had to be shielded before, and `z_sendmany` from a legacy transparent address
selects that address's mature coinbase for a send with a transparent recipient and makes change
(before step 2 it leaves the coinbase out of such a send and a coinbase send makes no change, on
every network, as before). `z_sendmany` from `ANY_TADDR` never selects coinbase, as before.
`z_shieldcoinbase` is unchanged. The wallet's own post-quantum mining address from step 2 is under
"The miner's payout" above.

### The four-part check and the in-tier answer

DigiByte has no equivalent. It has no shielded pool and so no rule that coinbase be shielded; its
only coinbase spend rule is maturity (`src/consensus/tx_verify.cpp`, `COINBASE_MATURITY`), and
DigiDollar adds nothing to it. Nothing is ported. The reference is Zcash's rule as Ycash carries it:
`CheckTxInputs` (`src/main.cpp`) refuses a spend of a coinbase coin that has a transparent output,
using a per-network flag (`fCoinbaseMustBeShielded`) and a test of the spending transaction's
`vout` alone. That mechanism knows nothing of the spent coin's script and has no rule on what a
coinbase may pay. So the adaptation is two additions and no change to the existing test: one more
condition on that refusal (`IsCoinbaseShieldingWaived`), and one check in the coinbase part of
`ContextualCheckTransaction`.

The scheme rule (`bad-cb-pq-scheme-inactive`) is a second addition to that coinbase check, with its
own four-part check: DigiByte has no coinbase output rule and no signature scheme with an
activation height of its own inside a script template (its Schnorr/Taproot paths activate as one
BIP9 deployment, `src/versionbits.cpp`); nothing is ported. The Ycash equivalent is `OP_CHECKPQSIG`
with a per-scheme script flag set by height (`GetVaultScriptFlags`), which refuses a spend of an
inactive scheme and has nothing to say about creating such an output. So the adaptation is a test
on coinbase outputs, from step 1, with the predicate the flags already use. In-tier: the same
rung as the rule it extends (a height-gated check on a script template; no opcode, no field, no
state); nothing cheaper exists, since a start-up rule tying the heights would not bind a miner on
a network where the scheme's height is later or absent. Given up: before step 1 such a coinbase
stays valid (the rule is not made retroactive to PQREADY), and the exemption does not ask the
scheme (the script check does).

In-tier: a height-gated rule on two existing checks. It matches a script template the upgrade
already defines; it adds no opcode (`OP_CHECKPQSIG` is used as it is), no transaction field and no
state (step 1 reads the spent coin's script, already in the coins view; step 2 reads the coinbase
and the height). An opcode or a field could not express it: the rule is about which outputs a
coinbase may create and which coins a later transaction must shield, and neither is decided inside
a script. Given up for the smaller footprint: one uniform rule from one height, and a general
"eligible coinbase script" mechanism.

## The post-quantum features of 6.25.0-beta7

Two features on top of `OP_CHECKPQSIG`, neither with an upgrade or a branch ID of its own: shared signatures and Falcon multisig.
This section holds what they have in common; each has its own part below. The third, Bonsai, is on ycash6 and kogany only.

**Two heights each, for two questions.**

| | Consensus height | First-use height |
|---|---|---|
| Question | May a block hold it? | Does this node relay it, put it in a template, or let its wallet make it? |
| Asked by | `IsPQFeatureActive`, the script flags | `IsPQFeatureUsable`, and the peer minimum |
| Shared signatures | PQREADY's | `nPQFeaturesUseHeight` for both, never below the consensus height |
| Falcon multisig | the later of PQREADY's and `pqFalconHeight` | the same |

The first-use height (`H_U`, `nPQFeaturesUseHeight`) is policy and never part of a block's verdict: every node of a network can be
updated before the first such transaction is made. 0 means none: each feature is used from its consensus height, and there is no peer
minimum.

**The peer minimum.** `nPQFeaturesProtocolVersion` (270400 on the fast testnet, 0 elsewhere) is advertised at once and asked of peers
from tip `H_U - 1` (`MinPeerProtoVersionAt`), the tip at which the mempool first takes a new form: a connected peer below it is
disconnected at its next message, a new connection is refused as obsolete. (270300 is asked from tip step 1.) Serialization stays at
270200.

**After a reorganisation to a tip below `H_U - 1`** older peers can connect again. A mempool may still hold new-form transactions.
They must then be neither mined nor announced: older peers refuse them and may score this node. This build has the rule: such a
transaction is neither announced nor put in a template (`PQFeatureRelayRefusal`).

**The fast testnet's first-use height is 543,210**, set at the 6.25.0-beta7 cut (`src/chainparams.cpp`, the same as ycash6's):
its peer minimum 270400 starts at tip 543,209. `qa/yellowback-release-heights.sh` refuses a release without it (rule R12).
Mainnet, testnet-yb-slow and testnet-legacy have no PQREADY height, so they have none of the features.

    -pqfeaturesuseheight=<h>         the first-use height (default: 0)
    -pqfeaturesprotocolversion=<v>   the version to advertise, and to ask of peers from the tip below the first-use height (default: 0)

The two options are for regtest; another network refuses to start with one. Refused on every network: `The first-use height of the
post-quantum features requires PQREADY active at or below it`, and a schedule whose peer minimum is above the version the node itself
advertises. The first-use height is not recorded in the block database.

What a client reads is `getblockchaininfo.pqfeatures` (doc/yellowback-rpc.md). Test: `qa/rpc-tests/pq_features_peer_minimum.py` and
`src/test/pq_features_tests.cpp`.

### Shared signatures

The consensus rule only (`PQSharedBuilt()`, `src/script/pqshared.cpp`). A group is the inputs of one transaction that
spend `TX_PQPKH` coins of one script: the lowest carries the signature, every other has an empty scriptSig
(`ComputePQShared`). `VerifyScript` runs `PQSharedPrecheck` first, under `SCRIPT_VERIFY_PQ`: valid in a block from PQREADY's
height (`PQFeature::SHARED`), with no script flag of its own. Below the first-use height the mempool refuses a transaction
with a group (`pq-shared-signature-not-yet`, `PQFeatureRelayRefusal`), and it is neither announced nor put in a template; on
the fast testnet it is usable from 543,210.

Not built: the wallet does not make a group. `SignPQSharedGroups` (`src/script/pqsharedsign.cpp`) refuses and nothing calls
it; `-pqsharesigs` is in the help (`src/init.cpp`) but not read. Tests: `src/test/pq_shared_tests.cpp`,
`src/test/pq_hooks_tests.cpp`, `src/test/pq_features_tests.cpp`, `qa/rpc-tests/pq_shared_blocks.py`.

### Falcon multisig

The consensus rule only (`PQMultisigBuilt()` true, `PQMultisigFormsBuilt()` false, `src/script/pqmultisig.cpp`).
`OP_CHECKPQMULTISIG` (0xc3) checks k of n Falcon signatures, 1 <= k <= n <= 16, against a policy committed by its hash
(`EvalPQMultisig`). It needs `SCRIPT_VERIFY_PQ` (else `SCRIPT_ERR_BAD_OPCODE`) and `SCRIPT_VERIFY_PQ_FALCON` (else
`SCRIPT_ERR_PQ_SCHEME`), so it is valid in a block from the later of PQREADY's height and `pqFalconHeight`
(`PQFeature::MULTISIG`). It counts as the script's one post-quantum check (`SCRIPT_ERR_PQ_COUNT`). A transaction with an
input that uses it is refused by the mempool below the first-use height (`pq-multisig-not-yet`), and neither announced nor
put in a template; on the fast testnet it is usable from 543,210.

Not built (the forms): `TX_PQMULTISIG` in `Solver`, the `sqk…`/`tqk…`/`rqk…` address (`src/key_io.cpp`), the address index
type, the value pool and the relay rules (`src/script/pqmultisig.h`); such an output is an unknown script outside the
interpreter. The wallet has no multisig policies (`src/wallet/pqmultisig.h` is empty). Tests: `src/test/pq_multisig_tests.cpp`,
`src/test/pq_forms_tests.cpp`, `src/test/pq_hooks_tests.cpp`, `src/test/pq_features_tests.cpp`.

### Bonsai

Never on this line: scheme 3 is `SCRIPT_ERR_PQ_SCHEME` at every height, there is no Bonsai height and no `-pqbonsaiheight`.
`PQFeature::BONSAI` and the script flag `SCRIPT_VERIFY_PQ_BONSAI` exist only to keep their places; nothing sets the flag. On a network
with a Bonsai height (none has one yet) this node refuses a block that spends a scheme 3 coin.

## Regtest

    -pqcoinbaseheight=<h>        step 1 (default: PQREADY's height)
    -pqcoinbaseonlyheight=<h>    step 2 (default: never)
    -regtestshieldcoinbase       coinbase must be shielded, as on the public networks

On regtest step 1 is PQREADY's height unless `-pqcoinbaseheight` says otherwise, so a script that
turns the shielding rule on and wants the rule as it was before step 1 sets a height it never
reaches (`wallet_pq_coinbase_spend.py`, `wallet_pq_shieldcoinbase.py`).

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

`getblocktemplate` and `getcoinbasetemplatefor` carry the coinbase rule's state for a pool:

    "pqcoinbase": { "step": 0|1|2, "step1height": n, "step2height": n }

The object is present only on a network that has a step 1 height, so on every other network the
two calls answer exactly as before. `step` is the step in force at the template's height (0: the old rule; 1: a post-quantum payout is
spent without shielding; 2: a coinbase pays post-quantum addresses only). The heights are the
network's, `-1` for one that is not set; `step2height: -1` means step 2 is never enforced. A pool
that pays by `getcoinbasetemplatefor` refuses a miner whose address kind is not `pq` once
`height >= step2height >= 0`, and can warn before. From step 2 `getcoinbasetemplatefor` refuses
`p2pkh`, `p2sh` and `sapling` with `Address type cannot receive a coinbase at height <h>: <kind>
(a coinbase pays post-quantum addresses only from height <h2>)` (the existing error, code -5, with
the reason appended).

`rpcversion` is **15** (`YELLOWBACK_RPC_VERSION` in `src/rpc/yellowback.cpp`; 15 is the features of 6.25.0-beta7, above). The coinbase
rule took 14: this line moved from 11 to 14 for these additions, as ycash6 moved from 13 to 14, so every node line reports one number
(the lead architect's decision of 2026-12-13). 12 and 13 are the Yugen line's steps (the `yugen_*`
calls and Yugen free movement); this line has no Yugen and never took
them. No `yed_*`, `vault_*` or `set_*` result changes shape. The wire format stays that of protocol version 270200.

### What a pool needs

Two public guides restate this for their readers: [Mining pools and post-quantum
payouts](pool-operators-pq-payouts.md) and [Post-quantum payout addresses: a guide for mining software
developers](mining-software-pq-addresses.md).

| | |
|---|---|
| The field | `getblocktemplate.pqcoinbase` and `getcoinbasetemplatefor.pqcoinbase`: `{"step": 0\|1\|2, "step1height": n, "step2height": n}`, integers, `-1` for a height the network does not have. Absent on a network with no step 1 height (every public network today) |
| Step 0 (`height < step1height`) | A coinbase may pay any script. A post-quantum payout, by `getcoinbasetemplatefor` or the node's own miner (`-mineraddress`), is valid from PQREADY, and its coin must be shielded like any coinbase (`z_shieldcoinbase`, or `z_sendmany` to shielded recipients with no change). Below PQREADY: `pq-coinbase-miner-address: the post-quantum -mineraddress is paid from height <h0> (the PQREADY upgrade); the next block is <h>`, so a post-quantum `-mineraddress` is set at or after PQREADY's height (in practice in the grace period); a node started with one below it logs a warning naming the height. Consensus takes a coinbase that pays a scheme that is not active yet; this node's RPCs do not build one (the next row) |
| A scheme that is not active (FN-DSA-512 below the Falcon height), at any step | `getcoinbasetemplatefor`: code -5, `Address type cannot receive a coinbase at height <h>: pq (the address's signature scheme is not active at that height)`. The node's own miner: `` pq-coinbase-miner-address: the signature scheme of the post-quantum -mineraddress is not active at height <h>, so its reward could not be spent; use an address of an active scheme (`getnewaddress pqslh` makes an SLH-DSA-SHA2-128s one) ``. From step 1 a block that pays one is refused: `bad-cb-pq-scheme-inactive` |
| Step 1 (the grace period) | Nothing a pool must change, unless it pays a scheme that is not active (the row above). A post-quantum payout is spent to any output once mature, whenever it was mined (the test is the spend's height). Other payouts keep the shielding rule |
| Step 2 (`height >= step2height >= 0`) | Every coinbase output with a value pays a post-quantum address (`0x20 <keyHash:32> OP_1\|OP_2 OP_CHECKPQSIG`, 35 bytes); no Sapling output. A zero-value data output is allowed |
| `submitblock` reject reasons | From step 2: `bad-cb-pq-only-shielded-output` (a Sapling output); `bad-cb-pq-only-output-not-pq` (an output of value at any other script: P2PKH, P2SH, P2PK, an unknown scheme byte, a key hash that is not 32 bytes, the fund's script). From step 1: `bad-cb-pq-scheme-inactive` (an output of value at a post-quantum script whose scheme is not active at the block's height). Where more than one applies the order is shielded, scheme, output ("Cross-line contract") |
| `getcoinbasetemplatefor` from step 2 | kind `pq` only; otherwise code -5, `Address type cannot receive a coinbase at height <h>: <kind> (a coinbase pays post-quantum addresses only from height <step2height>)`. `"fund": 0`, `"fundrule": "none"` whatever `-ydf` says: the fund output is left out, the miner is paid `subsidy + fees` (in `getblocktemplate`, `coinbasetxn.foundersreward` and `ydfpercentage` are 0 then, as `getblocksubsidy.founders` is) |
| `getblocktemplate`, `generate`, the built-in miner from step 2 | with no `-mineraddress` the wallet's own post-quantum mining address is paid, with no restart (a `generate <n>` across the height and a long poll that wakes on the last block below it included). With a `-mineraddress` that is not post-quantum, or a wallet that cannot make the key: `` pq-coinbase-miner-address: from height <step2height> a coinbase pays post-quantum addresses only (the post-quantum-only coinbase height, step 2), and <-mineraddress is not a post-quantum address \| this node has no -mineraddress and its wallet could not make a post-quantum mining address (it is locked or has no seed)>. <the wallet case only: If the wallet is locked, unlock it (`walletpassphrase`): mining resumes with no restart, and the address is kept when it is locked again. If it has no seed: >Make a post-quantum address with `getnewaddress pq` (or take one of another wallet), put mineraddress=<that address> in the configuration file (and minetolocalwallet=0 if the address is not this wallet's) and restart the node ``. The built-in miner logs the refusal once and waits; it mines on when the refusal ends. `getblocksubsidy.founders` is 0 |
| The Yellowback price tag | Unchanged on both sides of the height (it is in the scriptSig). A v1 tag (a P2PKH payout address) stays valid in a coinbase that pays post-quantum addresses; the fee payee it names is paid by mints, not by a coinbase |
| Start-up refusals | A post-quantum `-mineraddress` on a network with no PQREADY height: `Invalid address for -mineraddress=<addr>: '<a>' (a post-quantum address is paid from the PQREADY upgrade, which this network does not have; a transparent address must be P2PKH; P2SH is not supported)`. An FN-DSA-512 one on a network with no Falcon height: `Invalid address for -mineraddress=<addr>: '<a>' (an FN-DSA-512 address: this network has no height for that signature scheme, so the reward could never be spent; use an SLH-DSA-SHA2-128s address)`. A `-mineraddress` that is not post-quantum where the next block is under step 2: `Invalid address for -mineraddress=<addr>: '<a>' (from height <step2height> a coinbase pays post-quantum addresses only; set a post-quantum address)`. The heights (compiled on a public network, flags on regtest): `The post-quantum coinbase height (step 1) requires PQREADY active at or below it`; `The post-quantum-only coinbase height (step 2) requires a post-quantum coinbase height (step 1)`; `The post-quantum-only coinbase height (step 2) must be above the post-quantum coinbase height (step 1)`; `The post-quantum-only coinbase height (step 2) must not be below the end of the development-fund mandate`; `The post-quantum-only coinbase height (step 2) must not be at a height that still requires the founders' reward (before the Ycash upgrade)`; a height changed at or below a block the node holds: `The heights of the post-quantum coinbase rule have changed (...) You need to rebuild the database using -reindex` ("Changed heights"); off regtest, `-pqcoinbaseheight and -pqcoinbaseonlyheight may only be used on regtest.` |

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

The coinbase rule: `qa/rpc-tests/pqready_coinbase.py` (regtest with `-regtestshieldcoinbase`; start-up
refusals, the default, before step 1, the grace period, step 2, a reorg across each height, `-reindex`,
a node with no step 2 height), and in `pq_script_tests`: `pq_coinbase_script_predicate` (each scheme,
agreement with the registry for OP_1..OP_16, unknown scheme, wrong lengths, every other kind of
script), `pq_coinbase_step_heights`, `pq_coinbase_step2_contextual` (value-carrying and zero-value
outputs, mixed outputs, no step 2 height). `pqready_coinbase.py` also covers, at block level, the
post-quantum shape with a scheme byte that is not a registered scheme's `OP_n` and with a key hash
of 20, 31 or 33 bytes (valid coinbase outputs until step 2, refused from it), `z_sendmany` from a
legacy address on both sides of step 2, and the mempool after a reorg to below each height.
`qa/rpc-tests/pqready_coinbase_tag.py`: v1 and v2 price tags in the blocks around step 2, a v1 tag in
a post-quantum coinbase above it, a v2-tagged coinbase that pays a P2PKH script refused.
`qa/rpc-tests/pqready_mining_key.py`: no `-mineraddress`, mining through step 1 (P2PKH) and step 2
(the wallet's own address, each scheme), the same address after a restart, the reward spent to a
transparent address after maturity, and the refusal for a P2PKH `-mineraddress`.
`pqready_coinbase.py` also holds the boundary in blocks built by hand (a legacy and a P2SH coinbase
spent to a transparent output: refused in block B-1, held by block B; taken by the mempool at tip
B-1 and not at B-2), a P2SH coinbase in the grace period (not exempt), a coinbase with a negative
Sapling value balance (`bad-txns-valuebalance-nonzero` here; ycash6 does not decode it) or a JoinSplit (`bad-cb-has-joinsplits`)
at step 2, a post-quantum `-mineraddress` mining before step 1, and runs with `-checkmempool=1`
stated (regtest's default), so `CTxMemPool::check` passes after each of the two reorgs.

`qa/rpc-tests/pqready_coinbase_scheme.py`: a registered scheme that is not active. A Falcon coinbase
before step 1 (valid, not built by the node's RPCs), from step 1 (`bad-cb-pq-scheme-inactive`, alone
or beside valid outputs; value zero not examined), the coin mined before step 1 refused by the
script check until Falcon's height and spent to a transparent output at it, Falcon coinbases from
that height through step 2, and a network with no Falcon height (the order of the reasons at step
2, the wallet's SLH-DSA mining address, the start-up refusal of an FN-DSA-512 `-mineraddress`).
`qa/rpc-tests/pqready_mining_live.py`: a running miner across step 2: one `generate` call from
height 0 to past it; a `getblocktemplate` long poll, seen waiting by the node before the last block
below it arrives; the built-in miner (`-gen=1`) started once per block on each side (on regtest it
stops after each block it finds); the built-in miner started with the wallet locked at step 2,
waiting (one log line) and mining once the wallet is unlocked, and with a post-quantum
`-mineraddress` below PQREADY, waiting until a peer's blocks reach PQREADY and then mining; two
`getblocktemplate` calls at once at the last block below step 2 (one mining key, one log line); a
P2PKH and a Sapling `-mineraddress` refused by `getblocktemplate` and `generate` at the height, with
the start-up warning below it; an encrypted wallet locked at the height, unlocked once, locked
again; a post-quantum `-mineraddress` set before step 1 with a grace period of one block (paid from
PQREADY, shielded with `z_shieldcoinbase` before step 1, spent to a transparent address from it, no
restart).
`qa/rpc-tests/pqready_coinbase_heights.py`: the changed-height guard (each change at or below the
tip refused, `-reindex` and `-reindex-chainstate`, a `-reindex` that ends below the old tip, changes
above the tip), the Falcon height in the record (moved above the tip accepted, below it refused),
the founders' reward schedule refusal, and, with `PREV_YCASHD=<the previous release's ycashd>` set
(run by hand, not in CI: CI has no previous binary), a datadir of the previous release (no record)
refused with the no-record message and started with `-reindex`, and one with no step height started
as before. In `pq_script_tests`: `pq_coinbase_scheme_inactive` (the predicate, the rule at every
boundary with Falcon never active and active from a height between the steps, the order against the
step 2 reason) and `pq_coinbase_predicate_agrees_with_solver_and_pools`.

Not tested, and why: the built-in miner's loop running through step 2 without a pause (on regtest
the miner stops after each block it finds, stock behaviour; its wait on a refusal and its resumption
are tested, and the address is resolved by the same function as `generate`'s, which is tested);
the order of `bad-cb-pq-only-shielded-output` before `bad-cb-pq-scheme-inactive` in one coinbase (it
needs a hand-built Sapling coinbase; the order is the order of the code); a third scheme registered
in a test build. From the review of the miner and wallet changes: a wallet with no HD seed at step 2
(the harness has no such wallet; `GetNewPQKey` fails as for a locked wallet and the refusal is the
same, which is tested); a crash after the mining key is made and before the first block, and a
restore from the seed that finds the coinbase at that key (the key is derived from the seed and
written before it is used, as every post-quantum key the wallet makes); a downgrade and re-upgrade
(documented under "Changed heights"); a read-only `blocks/index` that makes the write fail, and a
record that cannot be read. ycash6's `yugen_pq_coinbase.py` and `pq_coinbase_run_scripts_all` (the
Yugen record run under step 2) have no counterpart here.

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
`pqready_coinbase`, `pqready_coinbase_tag`, `pqready_mining_key`, `pqready_coinbase_scheme`,
`pqready_coinbase_heights` and `pqready_mining_live` are in `YELLOWBACK_SCRIPTS` and registered too.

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
| The coinbase rule: consensus | `ContextualCheckTransaction` also refuses an Orchard bundle at step 2 | no Orchard: the Sapling outputs only; the three reasons, their order and the exemption are the same code |
| The coinbase rule: Yugen | bundle payee policy (mempool, template, `getcoinbasetemplatefor`), the `StaleInPool` sweep | none (no Yugen) |
| The coinbase rule: `rpcversion` | 13 to 14 | 11 to 14 (no 12 or 13: those are the Yugen steps) |
| The coinbase rule: where the template is refused | `BlockAssembler::CreateNewBlock`, before anything is built | `CreateNewBlock`, first thing under `cs_main` (the height is not known earlier) |
| The coinbase rule: a post-quantum `-mineraddress` at start-up | judged where `-mineraddress` is parsed (after `-nuparams`) | let through where `-mineraddress` is parsed (before `-nuparams` on this line) and judged with the step heights, after the schedule is final; the texts are the same. A P2SH `-mineraddress` is refused here with `(a transparent address must be P2PKH; P2SH is not supported)` |
| The coinbase rule: `-mineraddress` in the local wallet | `IsMine` | `HavePQKey` |
| The coinbase rule: `getblocktemplate` fund fields | `coinbasetxn.foundersreward` is the required amount only | `coinbasetxn.foundersreward` and `ydfpercentage` carry the voluntary `-ydf` share on this line, so both say 0 from step 2, where the output is left out |
| The coinbase rule: `z_sendmany` | `WalletTxBuilder` (`PreparePQTransaction`, the coinbase policy of the selector, `AddChangePayment`) | `AsyncRPCOperation_sendmany` (`select_pq_inputs`, `find_utxos`, the change refusal); the same behaviour |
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
