// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

// Each place outside consensus that asks for Falcon multisig (script type, destination, address, address index, value
// pool, relay policy), with its switch on and off (test/pq_hooks_forced.cpp). Built as part of test_pq_hooks.
// This line has no Bonsai: with the Bonsai switch forced on, its script and address are still unknown.

#include "base58.h"
#include "chainparams.h"
#include "clientversion.h"
#include "coins.h"
#include "addressindex.h"
#include "consensus/validation.h"
#include "dbwrapper.h"
#include "crypto/pq/sign.h"
#include "crypto/pq/scheme.h"
#include "experimental_features.h"
#include "hash.h"
#include "key_io.h"
#include "keystore.h"
#include "main.h"
#include "net.h"
#include "policy/policy.h"
#include "policy/pqfeatures.h"
#include "protocol.h"
#include "pqkey.h"
#include "rpc/server.h"
#include "script/ismine.h"
#include "script/sign.h"
#include "spentindex.h"
#include "script/standard.h"
#include "streams.h"
#include "test/pq_hooks_forced.h"
#include "test/test_bitcoin.h"
#include "txdb.h"
#include "undo.h"
#include "txmempool.h"
#include "utilstrencodings.h"
#include "valuepools.h"
#include "vault/template.h"
#include "yellowback/address.h"
#include "yellowback/params.h"
#include "yellowback/script.h"
#include "yellowback/tag.h"

#include <boost/test/unit_test.hpp>

#include <set>

#include <univalue.h>

// rpc/rawtransaction.cpp, rpc/blockchain.cpp
CTxDestination SpentInfoDestination(const COutPoint& prevout, CSpentIndexValue& spentInfo, std::map<uint256, CTransaction>* prevTxs);
UniValue blockToDeltasJSON(const CBlock& block, const CBlockIndex* blockindex);

typedef std::vector<unsigned char> valtype;

namespace {

const int NEVER = Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT;
const uint8_t SLH = pq::SCHEME_SLH_DSA_SHA2_128S, FALCON = pq::SCHEME_FN_DSA_512, BONSAI = pq::SCHEME_BONSAI;
const uint256 HASH = uint256S("1122334455667788990011223344556677889900112233445566778899001122");

CScript PQPKH(uint8_t scheme) { return CScript() << valtype(HASH.begin(), HASH.end()) << (int64_t)scheme << OP_CHECKPQSIG; }
CScript Multisig() { return CScript() << valtype(HASH.begin(), HASH.end()) << OP_2 << OP_CHECKPQMULTISIG; }

uint160 IndexKey(uint8_t first)
{
    valtype id(1, first);
    id.insert(id.end(), HASH.begin(), HASH.end());
    return Hash160(id);
}

/** The switches of one scope; all on again after it. */
struct Switches {
    Switches(bool forms, bool bonsai)
    {
        forced::multisigFormsBuilt = forms;
        forced::bonsaiBuilt = bonsai;
    }
    ~Switches() { forced::multisigFormsBuilt = forced::bonsaiBuilt = true; }
};

struct RegtestSetup : public TestingSetup {
    RegtestSetup() : TestingSetup(CBaseChainParams::REGTEST)
    {
        mapArgs["-pqfalcon"] = "1";   // Falcon from height 0
        SelectParams(CBaseChainParams::REGTEST);
    }
    ~RegtestSetup()
    {
        UpdateRegtestPQFeatures(0, 0);
        mapArgs.erase("-pqfalcon");
        SelectParams(CBaseChainParams::REGTEST);
    }
};

CMutableTransaction Tx(size_t inputs, uint32_t lockTime)
{
    CMutableTransaction m;
    m.fOverwintered = true;
    m.nVersionGroupId = SAPLING_VERSION_GROUP_ID;
    m.nVersion = SAPLING_TX_VERSION;
    m.nLockTime = lockTime;
    for (size_t i = 0; i < inputs; i++) m.vin.push_back(CTxIn(COutPoint(uint256S("77"), i)));
    m.vout.push_back(CTxOut(1000, CScript() << OP_TRUE));
    return m;
}

std::string MultisigAddress()
{
    valtype data = {0x4C, 0x55, 0x84};
    data.insert(data.end(), HASH.begin(), HASH.end());
    return EncodeBase58Check(data);
}

/** The answer of an RPC, or its error text after "error: ". */
UniValue Call(const std::string& name, const UniValue& params)
{
    try {
        const CRPCCommand* cmd = tableRPC[name];
        BOOST_REQUIRE_MESSAGE(cmd, name);
        return (*cmd->actor)(params, false);
    } catch (const UniValue& e) {
        return UniValue("error: " + find_value(e, "message").get_str());
    }
}

/** The address index key of the multisig output of HASH. */
uint160 MultisigIndexKey()
{
    valtype data = {0x02};
    data.insert(data.end(), HASH.begin(), HASH.end());
    return Hash160(data);
}

UniValue Params1(const UniValue& a)
{
    UniValue params(UniValue::VARR);
    params.push_back(a);
    return params;
}

/** The ids of every inv message in the node's send queue, in the order sent and with repeats; the queue is then emptied. */
std::vector<uint256> SentInvIds(CNode& node)
{
    std::vector<uint256> ids;
    for (const CSerializeData& msg : node.vSendMsg) {
        if (std::string(msg.begin() + MESSAGE_START_SIZE, msg.begin() + MESSAGE_START_SIZE + 3) != "inv") continue;
        CDataStream s(msg.begin() + CMessageHeader::HEADER_SIZE, msg.end(), SER_NETWORK, PROTOCOL_VERSION);
        std::vector<CInv> inv;
        s >> inv;
        for (const CInv& i : inv) ids.push_back(i.hash);
    }
    node.vSendMsg.clear();
    node.nSendSize = 0;
    return ids;
}

/** The commands in the node's send queue, which is then emptied. */
std::multiset<std::string> SentCommands(CNode& node)
{
    std::multiset<std::string> cmds;
    for (const CSerializeData& msg : node.vSendMsg)
        cmds.insert(std::string(&msg[MESSAGE_START_SIZE]));
    node.vSendMsg.clear();
    node.nSendSize = 0;
    return cmds;
}

/** The ids that wait in the node's queue of announcements. */
std::set<uint256> Queued(CNode& node)
{
    LOCK(node.cs_inventory);
    std::set<uint256> ids;
    for (const CInv& inv : node.vInventoryToSend) ids.insert(inv.hash);
    return ids;
}

std::set<uint256> Minus(const std::set<uint256>& a, const std::set<uint256>& b)
{
    std::set<uint256> r;
    for (const uint256& x : a)
        if (!b.count(x)) r.insert(x);
    return r;
}

/** `head` then `tail`, byte for byte. */
CScript Raw(valtype head, const valtype& tail)
{
    head.insert(head.end(), tail.begin(), tail.end());
    return CScript(head.begin(), head.end());
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(pq_hooks_forms_tests, RegtestSetup)

BOOST_AUTO_TEST_CASE(script_type_and_destination)
{
    // Both switches, neither, and each alone: a form asks its own switch.
    for (const auto& [ms, bz] : {std::pair{true, true}, std::pair{false, false}, std::pair{true, false}, std::pair{false, true}}) {
        Switches s(ms, bz);
        txnouttype type;
        std::vector<valtype> sol;
        CTxDestination dest;
        uint256 hash;

        // Falcon multisig.
        BOOST_CHECK_EQUAL(MatchPQMultisig(Multisig(), hash), ms);
        BOOST_CHECK_EQUAL(Solver(Multisig(), type, sol), ms);
        BOOST_CHECK_EQUAL(type, ms ? TX_PQMULTISIG : TX_NONSTANDARD);
        BOOST_CHECK_EQUAL(ExtractDestination(Multisig(), dest), ms);
        if (ms) {
            BOOST_CHECK(hash == HASH);
            BOOST_CHECK(sol == (std::vector<valtype>{{FALCON}, valtype(HASH.begin(), HASH.end())}));
            BOOST_CHECK(dest == CTxDestination(CPQMultisigID(FALCON, HASH)));
            BOOST_CHECK_EQUAL(ScriptSigArgsExpected(type, sol), -1);
            BOOST_CHECK_EQUAL(std::string(GetTxnOutputType(type)), "pqmultisig");
        }
        // The script of the id is the same with the switch off: only a matcher or a decoder gives an id.
        BOOST_CHECK(GetScriptForDestination(CPQMultisigID(FALCON, HASH)) == Multisig());
        for (const uint8_t scheme : {0, 1, 3}) BOOST_CHECK(GetScriptForDestination(CPQMultisigID(scheme, HASH)).empty());
        // Exactly the 35 bytes: no other scheme byte, opcode or length.
        for (const CScript& other : {CScript() << valtype(HASH.begin(), HASH.end()) << OP_1 << OP_CHECKPQMULTISIG,
                                     CScript() << valtype(HASH.begin(), HASH.end()) << OP_3 << OP_CHECKPQMULTISIG,
                                     CScript() << valtype(31, 7) << OP_2 << OP_CHECKPQMULTISIG,
                                     CScript(Multisig()) << OP_NOP, PQPKH(FALCON)})
            BOOST_CHECK(!MatchPQMultisig(other, hash));

        // Bonsai: never a TX_PQPKH here, whatever its switch says.
        BOOST_CHECK(!Solver(PQPKH(BONSAI), type, sol));
        BOOST_CHECK_EQUAL(type, TX_NONSTANDARD);
        BOOST_CHECK(!ExtractDestination(PQPKH(BONSAI), dest));
        BOOST_CHECK(GetScriptForPQKey(CPQKeyID(BONSAI, HASH)).empty());
        BOOST_CHECK(GetScriptForDestination(CPQKeyID(BONSAI, HASH)).empty());
        BOOST_CHECK(GetScriptForPQKey(CPQKeyID(4, HASH)).empty());
        // Schemes 1 and 2 do not depend on a switch.
        for (const uint8_t scheme : {SLH, FALCON}) {
            BOOST_CHECK(GetScriptForPQKey(CPQKeyID(scheme, HASH)) == PQPKH(scheme));
            BOOST_CHECK(Solver(PQPKH(scheme), type, sol) && type == TX_PQPKH);
        }
    }
}

// The functions that consensus reaches keep schemes 1 and 2, whatever the switches say.
BOOST_AUTO_TEST_CASE(consensus_callers_keep_two_schemes)
{
    const CPubKey server(ParseHex("0279be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"));
    for (const bool on : {true, false}) {
        Switches s(on, on);
        // The channel: no script for scheme 3, and a hand-made one is not matched.
        BOOST_CHECK(GetScriptForPQChannel(CPQKeyID(BONSAI, HASH), server, 3000000).empty());
        const CScript falconChannel = GetScriptForPQChannel(CPQKeyID(FALCON, HASH), server, 3000000);
        PQChannelParams cp;
        BOOST_REQUIRE(MatchPQChannel(falconChannel, cp));
        BOOST_CHECK(cp.client == CPQKeyID(FALCON, HASH));
        CScript bonsaiChannel = falconChannel;
        int swapped = 0;
        for (size_t i = 0; i + 1 < bonsaiChannel.size(); i++) {
            if (bonsaiChannel[i] == OP_2 && bonsaiChannel[i + 1] == OP_CHECKPQSIG) {
                bonsaiChannel[i] = OP_3;
                swapped++;
            }
        }
        BOOST_CHECK_EQUAL(swapped, 2);
        BOOST_CHECK(!MatchPQChannel(bonsaiChannel, cp));
        txnouttype type;
        std::vector<valtype> sol;
        BOOST_CHECK(!Solver(bonsaiChannel, type, sol));

        // A price tag's payee, a YED holder and a vault owner: never scheme 3, never a policy hash.
        BOOST_CHECK(!yellowback::Payee::FromScript(PQPKH(BONSAI)));
        BOOST_CHECK(!yellowback::Payee::FromScript(Multisig()));
        BOOST_CHECK(!yellowback::Payee::FromDestination(CPQKeyID(BONSAI, HASH)));
        BOOST_CHECK(!yellowback::Payee::FromDestination(CPQMultisigID(FALCON, HASH)));
        yellowback::Payee payee;
        payee.kind = BONSAI;
        payee.hash = HASH;
        BOOST_CHECK(!payee.IsValid());
        BOOST_CHECK(!yellowback::HolderKey(PQPKH(BONSAI)));
        BOOST_CHECK(!yellowback::HolderKey(Multisig()));
        vault::VaultParams v;
        v.tag = {'Y', 'E', 'D', 0};
        v.setId = v.cancelSetId = uint256S("c3c2");
        v.delay = 144;
        v.ownerHeight = 3000000;
        v.appHeight = 4000000;
        v.owner = CPQKeyID(FALCON, HASH);
        CScript vaultScript = vault::BuildVault(v);
        vault::VaultParams got;
        BOOST_REQUIRE(vault::ParseVault(vaultScript, got));
        swapped = 0;
        for (size_t i = 0; i + 1 < vaultScript.size(); i++) {
            if (vaultScript[i] == OP_2 && vaultScript[i + 1] == OP_CHECKPQSIG) {
                vaultScript[i] = OP_3;
                swapped++;
            }
        }
        BOOST_CHECK(swapped > 0);
        BOOST_CHECK(!vault::ParseVault(vaultScript, got));
    }
}

BOOST_AUTO_TEST_CASE(addresses)
{
    KeyIO keyIO(Params());
    valtype bonsaiData = {0x4C, 0x54, 0x77}, multisigData = {0x4C, 0x55, 0x84};
    bonsaiData.insert(bonsaiData.end(), HASH.begin(), HASH.end());
    multisigData.insert(multisigData.end(), HASH.begin(), HASH.end());
    const std::string rqb = EncodeBase58Check(bonsaiData), rqk = EncodeBase58Check(multisigData);
    BOOST_CHECK_EQUAL(rqb.substr(0, 3), "rqb");
    BOOST_CHECK_EQUAL(rqk.substr(0, 3), "rqk");
    BOOST_CHECK_EQUAL(rqb.size(), 53U);
    BOOST_CHECK_EQUAL(rqk.size(), 53U);
    const std::pair<const char*, const char*> prefixes[] = {{"main", "sq"}, {"test", "tq"}, {"regtest", "rq"}};
    for (const auto& [network, prefix] : prefixes) {
        valtype k = PQMultisigAddressVersion(network);
        BOOST_REQUIRE_EQUAL(k.size(), 3U);
        k.insert(k.end(), HASH.begin(), HASH.end());
        BOOST_CHECK_EQUAL(EncodeBase58Check(k).substr(0, 3), std::string(prefix) + "k");
    }
    // The bytes both C++ lines share.
    BOOST_CHECK(PQMultisigAddressVersion("main") == (valtype{0x4D, 0xDD, 0x99}));
    BOOST_CHECK(PQMultisigAddressVersion("test") == (valtype{0x4F, 0x65, 0xAE}));
    BOOST_CHECK(PQMultisigAddressVersion("regtest") == (valtype{0x4C, 0x55, 0x84}));
    BOOST_CHECK(PQMultisigAddressVersion("other").empty());

    // Both switches, neither, and each alone: a form asks its own switch.
    for (const auto& [ms, bz] : {std::pair{true, true}, std::pair{false, false}, std::pair{true, false}, std::pair{false, true}}) {
        Switches s(ms, bz);
        // Multisig: with the switch alone.
        BOOST_CHECK_EQUAL(keyIO.EncodeDestination(CPQMultisigID(FALCON, HASH)), ms ? rqk : "");
        BOOST_CHECK(keyIO.DecodeDestination(rqk) == (ms ? CTxDestination(CPQMultisigID(FALCON, HASH)) : CTxDestination(CNoDestination())));
        BOOST_CHECK_EQUAL(keyIO.EncodeDestination(CPQMultisigID(SLH, HASH)), "");
        BOOST_CHECK(!IsValidPaymentAddress(keyIO.DecodePaymentAddress(rqk)));
        // REJECTED: an rqb address, whatever the switch says.
        BOOST_CHECK_EQUAL(keyIO.EncodeDestination(CPQKeyID(BONSAI, HASH)), "");
        BOOST_CHECK(!IsValidDestination(keyIO.DecodeDestination(rqb)));
        BOOST_CHECK(!IsValidPaymentAddress(keyIO.DecodePaymentAddress(rqb)));
        // The addresses of schemes 1 and 2 do not change.
        for (const uint8_t scheme : {SLH, FALCON}) {
            const std::string a = keyIO.EncodeDestination(CPQKeyID(scheme, HASH));
            BOOST_CHECK_EQUAL(a.substr(0, 3), scheme == SLH ? "rqs" : "rqf");
            BOOST_CHECK(keyIO.DecodeDestination(a) == CTxDestination(CPQKeyID(scheme, HASH)));
        }
    }
    // A YED address of either form does not exist: no YED version decodes the two payloads.
    const yellowback::Params& yb = yellowback::ParamsForNetwork("regtest");
    CTxDestination dest;
    BOOST_CHECK(!yellowback::DecodeAddress(rqb, yb, dest));
    BOOST_CHECK(!yellowback::DecodeAddress(rqk, yb, dest));
    BOOST_CHECK(yb.pqAddressVersions.count(BONSAI) == 0);
}

BOOST_AUTO_TEST_CASE(address_index_type)
{
    // Both switches, neither, and each alone: a form asks its own switch.
    for (const auto& [ms, bz] : {std::pair{true, true}, std::pair{false, false}, std::pair{true, false}, std::pair{false, true}}) {
        Switches s(ms, bz);
        BOOST_CHECK_EQUAL(Multisig().GetType(), ms ? CScript::P2PQMULTISIG : CScript::UNKNOWN);
        BOOST_CHECK(Multisig().AddressHash() == (ms ? IndexKey(0x02) : uint160()));
        BOOST_CHECK_EQUAL(PQPKH(BONSAI).GetType(), CScript::UNKNOWN);
        BOOST_CHECK(PQPKH(BONSAI).AddressHash() == uint160());
        // A Falcon key and a policy with the same 32 bytes have the same hash under two types.
        BOOST_CHECK_EQUAL(PQPKH(FALCON).GetType(), CScript::P2PQPKH);
        BOOST_CHECK(PQPKH(FALCON).AddressHash() == IndexKey(0x02));
        BOOST_CHECK(PQPKH(SLH).AddressHash() == IndexKey(0x01));
    }
    BOOST_CHECK_EQUAL((int)CScript::P2PQPKH, 3);
    BOOST_CHECK_EQUAL((int)CScript::P2PQMULTISIG, 4);
}

BOOST_AUTO_TEST_CASE(value_pool_class)
{
    using namespace valuepools;
    // Both switches, neither, and each alone: a form asks its own switch.
    for (const auto& [ms, bz] : {std::pair{true, true}, std::pair{false, false}, std::pair{true, false}, std::pair{false, true}}) {
        Switches s(ms, bz);
        BOOST_CHECK(ClassifyTransparentScript(Multisig()).cls == (ms ? PoolClass::PQ_MULTISIG : PoolClass::TRANSPARENT_ECC));
        const ScriptClass b = ClassifyTransparentScript(PQPKH(BONSAI));
        BOOST_CHECK(b.cls == PoolClass::TRANSPARENT_ECC);
        BOOST_CHECK_EQUAL(b.pqScheme, 0);
        BOOST_CHECK_EQUAL(ClassifyTransparentScript(PQPKH(FALCON)).pqScheme, 2);

        Record r;
        AddOutput(r, CTxOut(5, PQPKH(SLH)), 1);
        AddOutput(r, CTxOut(7, PQPKH(FALCON)), 1);
        AddOutput(r, CTxOut(11, PQPKH(BONSAI)), 1);
        AddOutput(r, CTxOut(13, Multisig()), 1);
        AddOutput(r, CTxOut(17, CScript() << OP_TRUE), 1);
        BOOST_CHECK_EQUAL(r.transparent, 53);
        BOOST_CHECK_EQUAL(r.pq1, 5);
        BOOST_CHECK_EQUAL(r.pq2, 7);
        BOOST_CHECK_EQUAL(r.pq3, 0);
        BOOST_CHECK_EQUAL(r.multisig, ms ? 13 : 0);
        BOOST_CHECK_EQUAL(r.TransparentPQ(), 12);
        BOOST_CHECK_EQUAL(r.TransparentECC(), 41 - (ms ? 13 : 0));
        BOOST_CHECK(r.IsSane());
        // The record's form follows the amounts, not a switch.
        CDataStream ss(SER_DISK, CLIENT_VERSION);
        ss << r;
        BOOST_CHECK_EQUAL((int)(unsigned char)ss[0], ms ? 2 : 1);
        Record back;
        ss >> back;
        BOOST_CHECK(back == r && ss.empty());
        AddOutput(r, CTxOut(11, PQPKH(BONSAI)), -1);
        AddOutput(r, CTxOut(13, Multisig()), -1);
        BOOST_CHECK(r.pq3 == 0 && r.multisig == 0 && r.transparent == 29);
    }
}

// The multisig amount is held within [-MAX_MONEY, MAX_MONEY] at every step, like the others: two spends of
// MAX_MONEY from a class that holds nothing stop at the second, not at the end of the block.
BOOST_AUTO_TEST_CASE(value_pool_running_totals_are_bounded)
{
    using namespace valuepools;
    for (const bool on : {true, false}) {
        Switches s(on, on);
        {
            Record parent;
            parent.transparent = MAX_MONEY;
            BOOST_REQUIRE(parent.IsSane());
            CBlock block;
            block.vtx.push_back(CTransaction(Tx(2, 0)));
            CBlockUndo undo;
            undo.vtxundo.resize(1);
            undo.vtxundo[0].vprevout.assign(2, CTxInUndo(CTxOut(MAX_MONEY, Multisig())));
            Record out;
            std::string err;
            BOOST_CHECK(!ApplyBlock(parent, block, undo, out, err));
            // Off, the coins are plain transparent value: the total reaches -MAX_MONEY and the end check refuses.
            const std::string step = "a total leaves its range at transaction", end = "a total leaves its range (transparent";
            BOOST_CHECK_MESSAGE(err.compare(0, on ? step.size() : end.size(), on ? step : end) == 0, err);
        }
    }
}

BOOST_AUTO_TEST_CASE(standard_outputs)
{
    // The next block is 101 in every case; PQREADY and Falcon are active.
    for (auto idx : {Consensus::UPGRADE_OVERWINTER, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_PQREADY}) UpdateNetworkUpgradeParameters(idx, 50);
    BOOST_REQUIRE(IsPQFalconActive(Params().GetConsensus(), 101));
    const auto reason = [](const CScript& spk, CAmount value) {
        CMutableTransaction m = Tx(1, 0);
        m.vout[0] = CTxOut(value, spk);
        std::string why;
        return IsStandardTx(CTransaction(m), why, Params(), 101) ? std::string() : why;
    };
    for (const int useHeight : {0, 101, 102}) {
        UpdateRegtestPQFeatures(useHeight, 0);
        BOOST_CHECK_EQUAL(reason(Multisig(), COIN), useHeight <= 101 ? "" : "scriptpubkey");
        BOOST_CHECK_EQUAL(reason(PQPKH(BONSAI), COIN), "scriptpubkey");   // at every height, also with its switch on
        BOOST_CHECK_EQUAL(reason(PQPKH(FALCON), COIN), "");
        BOOST_CHECK_EQUAL(reason(PQPKH(SLH), COIN), "");
        {
            // A node without the form: an unknown script at every height.
            Switches off(false, false);
            BOOST_CHECK_EQUAL(reason(Multisig(), COIN), "scriptpubkey");
            BOOST_CHECK_EQUAL(reason(PQPKH(BONSAI), COIN), "scriptpubkey");
        }
        {
            // A node without the consensus rule has no usable multisig, whatever the forms switch says.
            forced::multisigBuilt = false;
            BOOST_CHECK_EQUAL(reason(Multisig(), COIN), "scriptpubkey");
            forced::multisigBuilt = true;
        }
    }
    UpdateRegtestPQFeatures(0, 0);

    // Dust: a multisig output is priced with the size the policy file names.
    forced::multisigDustSize = 8435;
    const CTxOut out(0, Multisig());
    BOOST_CHECK_EQUAL(GetSerializeSize(out, SER_DISK, 0), 44U);
    BOOST_CHECK_EQUAL(GetPQDustThreshold(out, CFeeRate(100)), 2541);
    BOOST_REQUIRE(GetPQDustThreshold(out, ::minRelayTxFee) > out.GetDustThreshold(::minRelayTxFee));
    BOOST_CHECK_EQUAL(reason(Multisig(), GetPQDustThreshold(out, ::minRelayTxFee) - 1), "dust");
    BOOST_CHECK_EQUAL(reason(Multisig(), GetPQDustThreshold(out, ::minRelayTxFee)), "");
    forced::multisigDustSize = 0;
    BOOST_CHECK_EQUAL(GetPQDustThreshold(out, CFeeRate(100)), 3 * 4);
    {
        Switches off(false, false);
        BOOST_CHECK_EQUAL(GetPQDustThreshold(out, CFeeRate(100)), out.GetDustThreshold(CFeeRate(100)));
    }
    BOOST_CHECK_EQUAL(PQSpendInputSize(BONSAI), 0U);
    for (const uint8_t scheme : {SLH, FALCON}) BOOST_CHECK(PQSpendInputSize(scheme) > 0);

    BOOST_CHECK(PQScriptScheme(Multisig(), TX_PQMULTISIG) == std::optional<uint8_t>(FALCON));
    for (auto idx : {Consensus::UPGRADE_PQREADY, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_OVERWINTER}) UpdateNetworkUpgradeParameters(idx, NEVER);
}

BOOST_AUTO_TEST_CASE(standard_inputs_and_sigops)
{
    CCoinsView base;
    CCoinsViewCache view(&base);
    CMutableTransaction fund = Tx(1, 1);
    fund.vout = {CTxOut(5000, Multisig()), CTxOut(5000, PQPKH(FALCON)), CTxOut(5000, PQPKH(FALCON)), CTxOut(5000, CScript() << OP_CHECKPQMULTISIG << OP_CHECKPQSIG)};
    const CTransaction fundTx(fund);
    view.ModifyCoins(fundTx.GetHash())->FromTx(fundTx, 1);
    const auto spend = [&](std::vector<uint32_t> outs) {
        CMutableTransaction m = Tx(outs.size(), 0);
        for (size_t i = 0; i < outs.size(); i++) m.vin[i].prevout = COutPoint(fundTx.GetHash(), outs[i]);
        return m;
    };
    const uint32_t branch = 0x50515231;

    // A multisig coin: the policy file is handed the pushes and decides.
    CMutableTransaction ms = spend({0});
    ms.vin[0].scriptSig = CScript() << valtype(3, 1) << valtype(5, 2) << OP_7;
    for (const bool ok : {true, false}) {
        forced::multisigInputOk = ok;
        forced::multisigInputCalls = 0;
        forced::multisigInputStack = 0;
        BOOST_CHECK_EQUAL(AreInputsStandard(CTransaction(ms), view, branch), ok);
        BOOST_CHECK_EQUAL(forced::multisigInputCalls, 1);
        BOOST_CHECK_EQUAL(forced::multisigInputStack, 3U);
    }
    forced::multisigInputOk = true;
    // Its scriptSig may be as large as a post-quantum one, and no larger: 17 pushes of 523 bytes and one of 109 or 110.
    for (const size_t last : {107, 108}) {
        CScript big;
        for (int i = 0; i < 17; i++) big << valtype(520, 1);
        big << valtype(last, 1);
        BOOST_CHECK_EQUAL(big.size(), MAX_STANDARD_PQ_SCRIPTSIG + (last - 107));
        ms.vin[0].scriptSig = big;
        BOOST_CHECK_EQUAL(AreInputsStandard(CTransaction(ms), view, branch), last == 107);
    }
    {
        // Without the form the coin's script is unknown: not standard, and the policy file is not asked.
        Switches off(false, true);
        forced::multisigInputCalls = 0;
        ms.vin[0].scriptSig = CScript() << OP_7;
        BOOST_CHECK(!AreInputsStandard(CTransaction(ms), view, branch));
        BOOST_CHECK_EQUAL(forced::multisigInputCalls, 0);
    }

    // Shared signatures: an input the policy file names a member is skipped, by both functions.
    CMutableTransaction two = spend({1, 2});
    two.vin[0].scriptSig = CScript() << OP_7;   // not the form of a Falcon spend
    forced::policyRoles.clear();
    forced::policyRolesCalls = 0;
    BOOST_CHECK(!AreInputsStandard(CTransaction(two), view, branch));
    BOOST_CHECK_EQUAL(forced::policyRolesCalls, 1);
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(two), view), 40U);
    BOOST_CHECK_EQUAL(forced::policyRolesCalls, 2);
    forced::policyRoles = {PQShareRole::MEMBER, PQShareRole::MEMBER};
    BOOST_CHECK(AreInputsStandard(CTransaction(two), view, branch));
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(two), view), 0U);
    forced::policyRoles = {PQShareRole::LEADER, PQShareRole::MEMBER};
    BOOST_CHECK(!AreInputsStandard(CTransaction(two), view, branch));   // the leader's scriptSig is checked as before
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(two), view), 20U);
    forced::policyRoles = {PQShareRole::MEMBER};                        // an answer shorter than the inputs
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(two), view), 20U);
    forced::policyRoles = {PQShareRole::NONE, PQShareRole::NONE, PQShareRole::MEMBER};   // and a longer one
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(two), view), 40U);
    forced::policyRoles.clear();

    // Sigops: per opcode in any script, and per input for a multisig coin.
    forced::multisigOpcodeSigOps = 320;
    forced::multisigInputSigOps = 60;
    BOOST_CHECK_EQUAL(GetPQSigOpCount(Multisig()), 320U);
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CScript() << OP_CHECKPQMULTISIG << OP_CHECKPQSIG << OP_CHECKPQMULTISIG), 660U);
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CScript() << valtype(8, OP_CHECKPQMULTISIG)), 0U);
    CMutableTransaction both = spend({0, 3});
    both.vin[0].scriptSig = CScript() << valtype(3, 9);
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(both), view), 60U + 340U);
    BOOST_CHECK(forced::multisigSigOpsScriptSig == both.vin[0].scriptSig);
    {
        Switches off(false, true);   // without the form: the count of the coin's script
        BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(both), view), 320U + 340U);
    }
    forced::multisigOpcodeSigOps = forced::multisigInputSigOps = 0;
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(both), view), 20U);
}

// The coins of a view, inputs from two transactions: each coin is its own input's.
BOOST_AUTO_TEST_CASE(relay_refusal_with_two_parents)
{
    Switches s(true, false);   // Bonsai is never usable here: with its switch on something would wait at every height
    Consensus::Params p = Params().GetConsensus();
    p.vUpgrades[Consensus::UPGRADE_PQREADY].nActivationHeight = 10;
    p.pqFalconHeight = 0;
    p.nPQFeaturesUseHeight = 18;
    CCoinsView base;
    CCoinsViewCache view(&base);
    CMutableTransaction a = Tx(1, 1), b = Tx(1, 2);
    a.vout = {CTxOut(1, CScript() << OP_TRUE), CTxOut(2, CScript() << OP_NOP)};
    b.vout = {CTxOut(3, CScript() << OP_DROP), CTxOut(4, Multisig()), CTxOut(5, CScript() << OP_DUP)};
    const CTransaction txA(a), txB(b);
    view.ModifyCoins(txA.GetHash())->FromTx(txA, 1);
    view.ModifyCoins(txB.GetHash())->FromTx(txB, 1);
    const auto ask = [&](std::vector<COutPoint> outs, uint32_t lockTime, int h) {
        CMutableTransaction m = Tx(outs.size(), lockTime);
        for (size_t i = 0; i < outs.size(); i++) m.vin[i].prevout = outs[i];
        forced::relaySpent.clear();
        return PQFeatureRelayRefusal(CTransaction(m), view, p, h).value_or("");
    };
    const COutPoint a0(txA.GetHash(), 0), a1(txA.GetHash(), 1), b0(txB.GetHash(), 0), b1(txB.GetHash(), 1), b2(txB.GetHash(), 2), b9(txB.GetHash(), 9);
    // The multisig coin is found wherever its parent stands among the inputs.
    BOOST_CHECK_EQUAL(ask({a0, b1}, 0, 17), "pq-multisig-not-yet");
    BOOST_CHECK_EQUAL(ask({b1, a0}, 0, 17), "pq-multisig-not-yet");
    BOOST_CHECK_EQUAL(ask({a0, b0, a1, b1}, 0, 17), "pq-multisig-not-yet");
    BOOST_CHECK_EQUAL(ask({a0, b0, a1, b2}, 0, 17), "");
    BOOST_CHECK_EQUAL(ask({a0, b1}, 0, 18), "");
    // The coins handed on are those of the inputs, in input order; an output that does not exist is an empty one.
    BOOST_CHECK_EQUAL(ask({b2, a1, b0, a0, b9}, forced::GROUP_LOCKTIME, 17), "pq-shared-signature-not-yet");
    BOOST_CHECK(forced::relaySpent == (std::vector<CTxOut>{txB.vout[2], txA.vout[1], txB.vout[0], txA.vout[0], CTxOut()}));
}

// The pool's parents are read without a copy for an announcement: the same answer and the same coins as the view gives.
BOOST_AUTO_TEST_CASE(relay_refusal_without_copies)
{
    Switches s(true, false);   // as above
    Consensus::Params p = Params().GetConsensus();
    p.vUpgrades[Consensus::UPGRADE_PQREADY].nActivationHeight = 10;
    p.pqFalconHeight = 0;
    p.nPQFeaturesUseHeight = 18;
    CCoinsView base;
    CCoinsViewCache tip(&base);
    CTxMemPool pool(::minRelayTxFee);
    // A in the chain with output 1 spent; B in the pool only; C in both, the chain's copy with output 0 spent.
    CMutableTransaction a = Tx(1, 1), b = Tx(1, 2), c = Tx(1, 3);
    a.vout = {CTxOut(1, Multisig()), CTxOut(2, Multisig()), CTxOut(3, CScript() << OP_NOP)};
    b.vout = {CTxOut(4, CScript() << OP_DROP), CTxOut(5, Multisig()), CTxOut(6, CScript() << OP_RETURN << OP_CHECKPQMULTISIG)};
    c.vout = {CTxOut(7, Multisig()), CTxOut(8, CScript() << OP_DUP)};
    const CTransaction txA(a), txB(b), txC(c);
    tip.ModifyCoins(txA.GetHash())->FromTx(txA, 1);
    tip.ModifyCoins(txA.GetHash())->Spend(1);
    tip.ModifyCoins(txC.GetHash())->FromTx(txC, 1);
    tip.ModifyCoins(txC.GetHash())->Spend(0);
    TestMemPoolEntryHelper entry;
    pool.addUnchecked(txB.GetHash(), entry.FromTx(b));
    pool.addUnchecked(txC.GetHash(), entry.FromTx(c));
    CCoinsViewMemPool view(&tip, pool);

    const auto out = [](const CTransaction& tx, uint32_t n) { return COutPoint(tx.GetHash(), n); };
    const COutPoint unknown(uint256S("99"), 0);
    struct Case { std::vector<COutPoint> outs; const char* at17; };
    const Case cases[] = {
        {{out(txA, 2)}, ""},
        {{out(txA, 0)}, "pq-multisig-not-yet"},                 // a coin of the chain
        {{out(txA, 1)}, ""},                                  // spent in the chain
        {{out(txA, 9)}, ""},                                  // no such output
        {{out(txB, 0)}, ""},
        {{out(txB, 1)}, "pq-multisig-not-yet"},                 // a coin of the pool
        {{out(txB, 2)}, ""},                                  // unspendable: not a coin
        {{out(txB, 9)}, ""},
        {{out(txC, 0)}, "pq-multisig-not-yet"},               // the pool's transaction, not the chain's spent copy
        {{out(txC, 1)}, ""},
        {{unknown}, ""},
        {{out(txA, 2), unknown, out(txB, 0), out(txC, 0)}, "pq-multisig-not-yet"},
        {{out(txC, 1), out(txB, 1), out(txA, 0)}, "pq-multisig-not-yet"},
    };
    for (const Case& k : cases) {
        for (const int h : {17, 18}) {
            for (const uint32_t lockTime : {0U, forced::GROUP_LOCKTIME}) {
                CMutableTransaction m = Tx(k.outs.size(), lockTime);
                for (size_t i = 0; i < k.outs.size(); i++) m.vin[i].prevout = k.outs[i];
                const CTransaction tx(m);
                forced::relaySpent.clear();
                const std::string copied = PQFeatureRelayRefusal(tx, view, p, h).value_or("");
                const std::vector<CTxOut> copiedSpent = forced::relaySpent;
                forced::relaySpent.clear();
                const std::string direct = PQFeatureRelayRefusal(tx, tip, pool, p, h).value_or("");
                BOOST_CHECK_EQUAL(direct, copied);
                BOOST_CHECK(forced::relaySpent == copiedSpent);
                BOOST_CHECK_EQUAL(forced::relaySpent.size(), h == 17 ? k.outs.size() : 0U);
                if (lockTime == 0) BOOST_CHECK_EQUAL(direct, h == 17 ? k.at17 : "");
                else BOOST_CHECK_EQUAL(direct, h == 17 ? "pq-shared-signature-not-yet" : "");
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(rpc_address_answers)
{
    const std::string rqk = MultisigAddress();
    for (const bool on : {true, false}) {
        Switches s(on, on);
        const UniValue v = Call("validateaddress", Params1(rqk));
        BOOST_REQUIRE(v.isObject());
        BOOST_CHECK_EQUAL(find_value(v, "isvalid").get_bool(), on);
        const UniValue z = Call("z_validateaddress", Params1(rqk));
        BOOST_REQUIRE(z.isObject());
        BOOST_CHECK_EQUAL(find_value(z, "isvalid").get_bool(), on);
        if (!on) {
            BOOST_CHECK_EQUAL(v.size(), 1U);
            BOOST_CHECK_EQUAL(z.size(), 1U);
            continue;
        }
        BOOST_CHECK_EQUAL(find_value(v, "address").get_str(), rqk);
        BOOST_CHECK_EQUAL(find_value(v, "scriptPubKey").get_str(), HexStr(Multisig()));
        if (v.exists("ismine")) BOOST_CHECK_EQUAL(find_value(v, "ismine").get_bool(), false);
        BOOST_CHECK_EQUAL(find_value(v, "isscript").get_bool(), false);
        BOOST_CHECK(find_value(v, "pqkeyhash").isNull());
        BOOST_CHECK_EQUAL(find_value(z, "address").get_str(), rqk);
        BOOST_CHECK_EQUAL(find_value(z, "type").get_str(), "pqmultisig");
        BOOST_CHECK_EQUAL(find_value(z, "isscript").get_bool(), false);
        if (z.exists("ismine")) BOOST_CHECK_EQUAL(find_value(z, "ismine").get_bool(), false);
        for (const UniValue* answer : {&v, &z}) {
            BOOST_CHECK_EQUAL(find_value(*answer, "pqscheme").get_int(), 2);
            const UniValue ms = find_value(*answer, "pqmultisig");
            BOOST_REQUIRE(ms.isObject());
            BOOST_CHECK_EQUAL(ms.size(), 3U);
            BOOST_CHECK_EQUAL(find_value(ms, "policyhash").get_str(), HexStr(HASH.begin(), HASH.end()));
            BOOST_CHECK(ms.exists("k") && ms["k"].isNull());
            BOOST_CHECK(ms.exists("n") && ms["n"].isNull());
        }
    }
}

// getaddressutxos: the request's address gives the key of type 4, and the row found under it is named as asked.
BOOST_AUTO_TEST_CASE(rpc_address_index)
{
    const std::string rqk = MultisigAddress();
    const bool before = fExperimentalInsightExplorer, beforeIndex = fAddressIndex;
    fExperimentalInsightExplorer = fAddressIndex = true;
    const uint160 key = MultisigIndexKey();
    {
        Switches s(true, true);
        BOOST_CHECK(Multisig().AddressHash() == key);
    }
    // One row under each type with this hash: only the multisig one is the address's.
    BOOST_REQUIRE(pblocktree->UpdateAddressUnspentIndex({
        {CAddressUnspentKey(CScript::P2PQMULTISIG, key, uint256S("51"), 1), CAddressUnspentValue(500, Multisig(), 7)},
        {CAddressUnspentKey(CScript::P2PQPKH, key, uint256S("52"), 2), CAddressUnspentValue(900, PQPKH(FALCON), 8)},
    }));
    UniValue request(UniValue::VOBJ), addresses(UniValue::VARR);
    addresses.push_back(rqk);
    request.pushKV("addresses", addresses);
    for (const bool on : {true, false}) {
        Switches s(on, on);
        const UniValue r = Call("getaddressutxos", Params1(request));
        if (!on) {
            BOOST_CHECK_EQUAL(r.get_str(), "error: Invalid address");
            continue;
        }
        BOOST_REQUIRE_MESSAGE(r.isArray(), r.write());
        BOOST_REQUIRE_EQUAL(r.size(), 1U);
        BOOST_CHECK_EQUAL(find_value(r[0], "address").get_str(), rqk);
        BOOST_CHECK_EQUAL(find_value(r[0], "txid").get_str(), uint256S("51").GetHex());
        BOOST_CHECK_EQUAL(find_value(r[0], "satoshis").get_int64(), 500);
    }
    fExperimentalInsightExplorer = before;
    fAddressIndex = beforeIndex;
}

BOOST_AUTO_TEST_CASE(rpc_spent_and_block_deltas)
{
    const std::string rqk = MultisigAddress();
    KeyIO keyIO(Params());
    CMutableTransaction parent = Tx(1, 0);
    parent.vout = {CTxOut(500, Multisig()), CTxOut(600, PQPKH(FALCON))};
    const CTransaction parentTx(parent);
    CMutableTransaction cb = parent;
    cb.vin[0].prevout.SetNull();
    CBlock block;
    block.vtx.push_back(CTransaction(cb));
    BOOST_REQUIRE(block.vtx[0].IsCoinBase());
    for (const bool on : {true, false}) {
        Switches s(on, on);
        const uint160 key = MultisigIndexKey();
        // The input of a spend: the index row says type 4 and the key; the address is read from the parent.
        std::map<uint256, CTransaction> prevTxs = {{parentTx.GetHash(), parentTx}};
        CSpentIndexValue info(uint256S("53"), 0, 9, 500, CScript::P2PQMULTISIG, key);
        CTxDestination dest = SpentInfoDestination(COutPoint(parentTx.GetHash(), 0), info, &prevTxs);
        BOOST_CHECK(dest == (on ? CTxDestination(CPQMultisigID(FALCON, HASH)) : CTxDestination(CNoDestination())));
        // A row that does not match the parent's output names nothing: the other output, another key, type 3.
        BOOST_CHECK(!IsValidDestination(SpentInfoDestination(COutPoint(parentTx.GetHash(), 1), info, &prevTxs)));
        CSpentIndexValue otherKey(uint256S("53"), 0, 9, 500, CScript::P2PQMULTISIG, uint160(std::vector<unsigned char>(20, 1)));
        BOOST_CHECK(!IsValidDestination(SpentInfoDestination(COutPoint(parentTx.GetHash(), 0), otherKey, &prevTxs)));
        CSpentIndexValue asKey(uint256S("53"), 0, 9, 500, CScript::P2PQPKH, key);
        BOOST_CHECK(!IsValidDestination(SpentInfoDestination(COutPoint(parentTx.GetHash(), 0), asKey, &prevTxs)));

        // getblockdeltas: the output's address.
        LOCK(cs_main);
        const UniValue deltas = blockToDeltasJSON(block, chainActive.Tip());
        const UniValue outputs = find_value(find_value(deltas, "deltas")[0], "outputs");
        BOOST_REQUIRE_EQUAL(outputs.size(), 2U);
        if (on) BOOST_CHECK_EQUAL(find_value(outputs[0], "address").get_str(), rqk);
        else BOOST_CHECK(!outputs[0].exists("address"));
        BOOST_CHECK_EQUAL(find_value(outputs[0], "satoshis").get_int64(), 500);
        BOOST_CHECK_EQUAL(find_value(outputs[1], "address").get_str(), keyIO.EncodeDestination(CPQKeyID(FALCON, HASH)));
    }
}

BOOST_AUTO_TEST_CASE(rpc_transparent_pools)
{
    const fs::path dir = fs::temp_directory_path() / fs::unique_path("pq-hooks-pools-%%%%-%%%%");
    const auto ids = [](const UniValue& arr, const char* key) {
        std::vector<std::string> v;
        for (size_t i = 0; i < arr.size(); i++) v.push_back(find_value(arr[i], key).getValStr());
        return v;
    };
    const auto zat = [](const UniValue& arr, const char* key, const std::string& id) -> int64_t {
        for (size_t i = 0; i < arr.size(); i++)
            if (find_value(arr[i], key).getValStr() == id) return find_value(arr[i], "chainValueZat").get_int64();
        return -1;
    };
    const std::vector<std::string> pools = {"transparent_ecc", "transparent_pq", "pq_channel", "vault", "vault_intent"};
    for (const bool on : {true, false}) {
        {
            Switches s(on, on);
            valuepools::Open(dir, true);
            BOOST_REQUIRE(valuepools::IsOpen());
            uint256 hGenesis = Params().GenesisBlock().GetHash(), h1 = uint256S("61");
            CBlockIndex iGenesis, i1;
            iGenesis.phashBlock = &hGenesis;
            iGenesis.nHeight = 0;
            i1.phashBlock = &h1;
            i1.pprev = &iGenesis;
            i1.nHeight = 1;
            CMutableTransaction cb = Tx(1, 0);
            cb.vin[0].prevout.SetNull();
            cb.vout = {CTxOut(500, Multisig()), CTxOut(70, PQPKH(BONSAI)), CTxOut(30, PQPKH(FALCON)), CTxOut(9, CScript() << OP_TRUE)};
            CBlock b1;
            b1.vtx.push_back(CTransaction(cb));
            valuepools::BlockConnected(b1, CBlockUndo(), &i1);
            const UniValue j = valuepools::TransparentPoolsToJSON(&i1, true);
            valuepools::Close();
            BOOST_REQUIRE_MESSAGE(find_value(j, "monitored").get_bool(), j.write());

            std::vector<std::string> expectedPools = pools;
            if (on) expectedPools.push_back("pq_multisig");
            BOOST_CHECK(ids(find_value(j, "pools"), "id") == expectedPools);
            const std::vector<std::string> expectedSchemes = {"1", "2"};
            BOOST_CHECK(ids(find_value(j, "pq_by_scheme"), "pqscheme") == expectedSchemes);
            BOOST_CHECK_EQUAL(zat(find_value(j, "pq_by_scheme"), "pqscheme", "2"), 30);
            if (on) {
                BOOST_CHECK_EQUAL(zat(find_value(j, "pools"), "id", "pq_multisig"), 500);
            }
            BOOST_CHECK_EQUAL(zat(find_value(j, "pools"), "id", "transparent_pq"), 30);
            BOOST_CHECK_EQUAL(zat(find_value(j, "pools"), "id", "transparent_ecc"), on ? 79 : 579);
        }
    }
    fs::remove_all(dir);
}

BOOST_AUTO_TEST_CASE(rpc_coinbase_template_refusal)
{
    UniValue tmpl(UniValue::VOBJ);
    tmpl.pushKV("previousblockhash", uint256S("71").GetHex());
    tmpl.pushKV("txids", UniValue(UniValue::VARR));
    UniValue params(UniValue::VARR);
    params.push_back(MultisigAddress());
    params.push_back(tmpl);
    for (const bool on : {true, false}) {
        Switches s(on, on);
        BOOST_CHECK_EQUAL(Call("getcoinbasetemplatefor", params).getValStr(),
                          on ? "error: a multisig address cannot receive a coinbase" : "error: Invalid address");
    }
}

// The wallet's key store holds a Falcon key whose hash is the policy hash of the output: the output is still not the
// wallet's to select, and the one-key signer does not sign it.
BOOST_AUTO_TEST_CASE(not_mine_and_not_signed_by_one_key)
{
    CPQKey key;
    BOOST_REQUIRE(key.Set(FALCON, CPQKey::Secret(pq::SeedSize(FALCON), 5)));
    const CPQKeyID id = key.GetID();
    BOOST_REQUIRE_EQUAL((int)id.scheme, (int)FALCON);
    CBasicKeyStore keystore;
    BOOST_REQUIRE(keystore.AddPQKey(key));
    const CScript keyScript = GetScriptForPQKey(id);
    const CScript multisig = CScript() << valtype(id.hash.begin(), id.hash.end()) << OP_2 << OP_CHECKPQMULTISIG;
    CMutableTransaction spend = Tx(1, 0);
    const uint32_t branch = 0x50515231;
    for (const bool on : {true, false}) {
        Switches s(on, on);
        BOOST_CHECK_EQUAL(IsMine(keystore, keyScript), ISMINE_SPENDABLE);
        BOOST_CHECK_EQUAL(IsMine(keystore, multisig), ISMINE_NO);
        BOOST_CHECK_EQUAL(IsMine(keystore, CTxDestination(CPQMultisigID(FALCON, id.hash))), ISMINE_NO);

        SignatureData one;
        BOOST_CHECK(!ProduceSignature(MutableTransactionSignatureCreator(&keystore, &spend, 0, 1000, SIGHASH_ALL), multisig, one, branch));
        BOOST_CHECK(one.scriptSig.empty());

        // Two partly signed copies: the longer one is kept, as for every form one call cannot combine.
        const SignatureData shorter(CScript() << valtype(10, 1)), longer(CScript() << valtype(10, 2) << valtype(20, 3));
        const BaseSignatureChecker checker;
        BOOST_CHECK(CombineSignatures(multisig, checker, shorter, longer, branch).scriptSig == longer.scriptSig);
        BOOST_CHECK(CombineSignatures(multisig, checker, longer, shorter, branch).scriptSig == longer.scriptSig);
    }
}

// The announcement test of SendMessages. An id is judged when it is about to go out, once for a peer: not while it
// waits for the trickle pass (as the 6.x node line's main.cpp, the loop over setInventoryTxToSend). A held-back id is sent on no
// kind of pass, leaves the queue and is not marked as known, so the same peer is told once the height is reached.
BOOST_AUTO_TEST_CASE(held_back_inv_is_judged_once)
{
    Switches s(true, false);   // Bonsai is never usable here: with its switch on something would wait at every height
    for (auto idx : {Consensus::UPGRADE_OVERWINTER, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_PQREADY}) UpdateNetworkUpgradeParameters(idx, 1);
    LOCK(cs_main);
    BOOST_REQUIRE_EQUAL(chainActive.Height(), 0);   // the next block is 1
    const size_t K = 64;
    CMutableTransaction fund = Tx(1, 1);
    fund.vout.clear();
    for (size_t i = 0; i < K; i++) fund.vout.push_back(CTxOut(COIN, CScript() << OP_CHECKPQMULTISIG));
    for (size_t i = 0; i < K; i++) fund.vout.push_back(CTxOut(COIN, CScript() << OP_NOP));
    const CTransaction fundTx(fund);
    pcoinsTip->ModifyCoins(fundTx.GetHash())->FromTx(fundTx, 1);
    std::set<uint256> forms, plains, all;
    TestMemPoolEntryHelper entry;
    for (size_t n = 0; n < 2 * K; n++) {
        CMutableTransaction m = Tx(1, 0);
        m.vin[0].prevout = COutPoint(fundTx.GetHash(), n);
        m.nExpiryHeight = 0;
        mempool.addUnchecked(m.GetHash(), entry.BranchId(0x50515231).Time(GetTime()).FromTx(m));
        (n < K ? forms : plains).insert(m.GetHash());
        all.insert(m.GetHash());
    }
    BOOST_REQUIRE_EQUAL(all.size(), 2 * K);
    const Consensus::Params& p = Params().GetConsensus();
    const CAddress addr(CService(CNetAddr("10.0.0.1"), 8233));
    const auto asSet = [](const std::vector<uint256>& v) { return std::set<uint256>(v.begin(), v.end()); };

    for (int n = 0; n < 2; n++) {   // each peer has its own count
        UpdateRegtestPQFeatures(2, 0);   // first use at 2: block 1 holds a multisig spend back
        BOOST_REQUIRE_EQUAL(PQFeatureRelayRefusal(mempool.mapTx.find(*forms.begin())->GetTx(), *pcoinsTip, mempool, p, 1).value_or(""), "pq-multisig-not-yet");
        CNode peer(INVALID_SOCKET, addr, "", true);
        peer.nVersion = PROTOCOL_VERSION;
        peer.fRelayTxes = true;
        for (const uint256& id : all) peer.PushInventory(CInv(MSG_TX, id));
        forced::relayJudgements = 0;

        // Five passes that do not trickle: one id in four goes out at once, the others wait and are not judged.
        std::set<uint256> waiting;
        for (int pass = 0; pass < 5; pass++) {
            SendMessages(p, &peer, false);
            const std::vector<uint256> sent = SentInvIds(peer);
            const std::set<uint256> q = Queued(peer);
            if (pass == 0) {
                waiting = q;
                BOOST_CHECK(!q.empty() && q.size() < 2 * K);
                BOOST_CHECK(!Minus(forms, q).empty());                        // a held-back id was about to go out
                BOOST_CHECK(asSet(sent) == Minus(plains, q));                 // and did not
                BOOST_CHECK_EQUAL(sent.size(), Minus(plains, q).size());
            } else {
                BOOST_CHECK(sent.empty());
                BOOST_CHECK(q == waiting);
            }
            BOOST_CHECK_EQUAL(forced::relayJudgements, (int)(2 * K - waiting.size()));
        }
        // The trickle pass sends the rest. Every id was judged once, however long it waited.
        SendMessages(p, &peer, true);
        std::vector<uint256> sent = SentInvIds(peer);
        BOOST_CHECK(asSet(sent) == Minus(waiting, forms));
        BOOST_CHECK_EQUAL(sent.size(), Minus(waiting, forms).size());
        BOOST_CHECK_EQUAL(forced::relayJudgements, (int)(2 * K));
        BOOST_CHECK(Queued(peer).empty());   // a held-back id does not stay in the queue

        // The height is reached. The same peer knows the plain ids and none of the held-back ones.
        UpdateRegtestPQFeatures(1, 0);
        for (const uint256& id : all) peer.PushInventory(CInv(MSG_TX, id));
        BOOST_CHECK(Queued(peer) == forms);
        SendMessages(p, &peer, true);
        sent = SentInvIds(peer);
        BOOST_CHECK(asSet(sent) == forms);
        BOOST_CHECK_EQUAL(sent.size(), K);
        BOOST_CHECK_EQUAL(forced::relayJudgements, (int)(2 * K));   // nothing waits now: no coin is read
    }

    // Two equal ids in one queue are sent once, as before; an id that is not in the pool is sent, as before.
    CNode twice(INVALID_SOCKET, addr, "", true);
    twice.nVersion = PROTOCOL_VERSION;
    twice.fRelayTxes = true;
    const uint256 notPooled = uint256S("abcd");
    for (const uint256& id : {*plains.begin(), *plains.begin(), notPooled}) twice.PushInventory(CInv(MSG_TX, id));
    SendMessages(p, &twice, true);
    BOOST_CHECK(SentInvIds(twice) == (std::vector<uint256>{*plains.begin(), notPooled}));

    mempool.clear();
    for (auto idx : {Consensus::UPGRADE_PQREADY, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_OVERWINTER}) UpdateNetworkUpgradeParameters(idx, NEVER);
}

// getdata for a transaction that has left the pool: its stored bytes are read back only while a feature waits.
BOOST_AUTO_TEST_CASE(getdata_reads_the_relay_store_only_while_a_feature_waits)
{
    Switches s(true, false);
    for (auto idx : {Consensus::UPGRADE_OVERWINTER, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_PQREADY}) UpdateNetworkUpgradeParameters(idx, 1);
    LOCK(cs_main);
    BOOST_REQUIRE_EQUAL(chainActive.Height(), 0);
    const Consensus::Params& p = Params().GetConsensus();
    // Stored bytes that are no transaction: reading them back throws.
    const CInv inv(MSG_TX, uint256S("abcd"));
    CDataStream junk(SER_NETWORK, PROTOCOL_VERSION);
    junk << (uint8_t)0xff;
    {
        LOCK(cs_mapRelay);
        mapRelay.clear();
        mapRelay.insert(std::make_pair(inv, junk));
    }
    CNode peer(INVALID_SOCKET, CAddress(CService(CNetAddr("10.0.0.1"), 8233)), "", true);
    peer.nVersion = PROTOCOL_VERSION;
    UpdateRegtestPQFeatures(1, 0);   // usable at the next block: nothing waits, nothing is read
    BOOST_CHECK(!AnyPQFeatureWaits(p, 1));
    peer.vRecvGetData = {inv};
    BOOST_CHECK_NO_THROW(ProcessMessages(Params(), &peer));
    BOOST_CHECK_EQUAL(SentCommands(peer).count("tx"), 1U);
    UpdateRegtestPQFeatures(2, 0);   // first use at 2: the stored transaction is read and judged
    BOOST_CHECK(AnyPQFeatureWaits(p, 1));
    BOOST_CHECK(!AnyPQFeatureWaits(p, 2));
    peer.vRecvGetData = {inv};
    BOOST_CHECK_THROW(ProcessMessages(Params(), &peer), std::ios_base::failure);
    SentCommands(peer);
    {
        LOCK(cs_mapRelay);
        mapRelay.clear();
    }
    for (auto idx : {Consensus::UPGRADE_PQREADY, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_OVERWINTER}) UpdateNetworkUpgradeParameters(idx, NEVER);
}

// A script one byte away from the form is no multisig output for the matcher, the address index or the value pool.
BOOST_AUTO_TEST_CASE(script_near_misses)
{
    Switches s(true, false);
    const valtype h32(HASH.begin(), HASH.end());
    valtype pushed = {0x20};
    pushed.insert(pushed.end(), h32.begin(), h32.end());
    BOOST_REQUIRE(Raw(pushed, {0x52, 0xc3}) == Multisig());
    std::vector<CScript> misses;
    for (const unsigned char first : {0x1f, 0x21, 0x00, 0x4c}) {   // 35 bytes with another first byte
        valtype v = {first};
        v.insert(v.end(), h32.begin(), h32.end());
        misses.push_back(Raw(v, {0x52, 0xc3}));
    }
    misses.push_back(Raw(pushed, {0x52, 0xc3, 0x61}));   // a byte more, at the end
    misses.push_back(Raw(pushed, {0x52, 0xc3, 0xc3}));
    {
        valtype v = {0x61};                              // and in front
        v.insert(v.end(), pushed.begin(), pushed.end());
        misses.push_back(Raw(v, {0x52, 0xc3}));
    }
    misses.push_back(Raw(pushed, {0x52}));               // a byte less
    misses.push_back(Raw(pushed, {0xc3}));
    misses.push_back(Raw(pushed, {0x52, 0xc4}));         // the neighbours of the two last bytes (0xc2 below)
    misses.push_back(Raw(pushed, {0x51, 0xc3}));
    misses.push_back(Raw(pushed, {0x53, 0xc3}));
    for (const CScript& m : misses) {
        const std::string hex = HexStr(m.begin(), m.end());
        txnouttype type;
        std::vector<valtype> sol;
        uint256 hash;
        CTxDestination dest;
        BOOST_CHECK_MESSAGE(!MatchPQMultisig(m, hash), hex);
        BOOST_CHECK_MESSAGE(!Solver(m, type, sol) && type == TX_NONSTANDARD, hex);
        BOOST_CHECK_MESSAGE(!ExtractDestination(m, dest), hex);
        BOOST_CHECK_MESSAGE(m.GetType() == CScript::UNKNOWN, hex);
        BOOST_CHECK_MESSAGE(m.AddressHash() == uint160(), hex);
        BOOST_CHECK_MESSAGE(valuepools::ClassifyTransparentScript(m).cls == valuepools::PoolClass::TRANSPARENT_ECC, hex);
    }
    // The other neighbour of the last byte is the script of a Falcon key: its own type everywhere.
    const CScript key = Raw(pushed, {0x52, 0xc2});
    uint256 hash;
    BOOST_REQUIRE(key == PQPKH(FALCON));
    BOOST_CHECK(!MatchPQMultisig(key, hash));
    BOOST_CHECK_EQUAL(key.GetType(), CScript::P2PQPKH);
    BOOST_CHECK(valuepools::ClassifyTransparentScript(key).cls == valuepools::PoolClass::TRANSPARENT_PQ);
}

// The address: one version per network, exactly 32 bytes after it. The id: equal and ordered by scheme and hash.
BOOST_AUTO_TEST_CASE(address_near_misses_and_id_order)
{
    Switches s(true, false);
    const auto address = [](valtype version, size_t n) {
        version.insert(version.end(), HASH.begin(), HASH.begin() + std::min<size_t>(n, 32));
        if (n > 32) version.insert(version.end(), n - 32, 0x11);
        return EncodeBase58Check(version);
    };
    KeyIO keyIO(Params());
    BOOST_CHECK(keyIO.DecodeDestination(address({0x4C, 0x55, 0x84}, 32)) == CTxDestination(CPQMultisigID(FALCON, HASH)));
    BOOST_CHECK(!IsValidDestination(keyIO.DecodeDestination(address({0x4C, 0x55, 0x84}, 33))));
    BOOST_CHECK(!IsValidDestination(keyIO.DecodeDestination(address({0x4C, 0x55, 0x84}, 31))));
    BOOST_CHECK(!IsValidDestination(keyIO.DecodeDestination(address({0x4C, 0x55}, 33))));
    for (const valtype& version : {valtype{0x4C, 0x55, 0x85}, valtype{0x4C, 0x55, 0x83}, valtype{0x4C, 0x54, 0x84}, valtype{0x4D, 0x55, 0x84}})
        BOOST_CHECK_MESSAGE(!IsValidDestination(keyIO.DecodeDestination(address(version, 32))), HexStr(version));

    // Each network reads and writes its own version and refuses the two others.
    for (const char* network : {"main", "test", "regtest"}) {
        KeyIO k(Params(network));
        for (const char* of : {"main", "test", "regtest"}) {
            const std::string a = address(PQMultisigAddressVersion(of), 32);
            const CTxDestination dest = k.DecodeDestination(a);
            if (std::string(network) == of) {
                BOOST_CHECK_MESSAGE(dest == CTxDestination(CPQMultisigID(FALCON, HASH)), network);
                BOOST_CHECK_EQUAL(k.EncodeDestination(CPQMultisigID(FALCON, HASH)), a);
            } else {
                BOOST_CHECK_MESSAGE(!IsValidDestination(dest), network << " reads an address of " << of);
            }
        }
    }

    const CPQMultisigID a(FALCON, HASH), b(FALCON, uint256S("22")), c(SLH, HASH);
    BOOST_CHECK(a == a && !(a != a));
    BOOST_CHECK(a != b && !(a == b));
    BOOST_CHECK(a != c && !(a == c));
    BOOST_CHECK(!(a < a));
    BOOST_CHECK((a < b) != (b < a));
    BOOST_CHECK(c < a && !(a < c) && c < b && !(b < c));   // the scheme first
    BOOST_CHECK_EQUAL((std::set<CPQMultisigID>{a, b, c}).size(), 3U);
    std::map<CTxDestination, int> book;
    book[a] = 1;
    book[b] = 2;
    book[CPQKeyID(FALCON, HASH)] = 3;   // a key with the same 32 bytes is another destination
    BOOST_CHECK_EQUAL(book.size(), 3U);
    BOOST_CHECK(book[a] == 1 && book[b] == 2);
}

// A multisig input whose scriptSig does not run is not standard, and the policy file is not asked.
BOOST_AUTO_TEST_CASE(multisig_input_that_does_not_run)
{
    Switches s(true, false);
    CCoinsView base;
    CCoinsViewCache view(&base);
    CMutableTransaction fund = Tx(1, 1);
    fund.vout = {CTxOut(5000, Multisig())};
    const CTransaction fundTx(fund);
    view.ModifyCoins(fundTx.GetHash())->FromTx(fundTx, 1);
    CMutableTransaction ms = Tx(1, 0);
    ms.vin[0].prevout = COutPoint(fundTx.GetHash(), 0);
    const uint32_t branch = 0x50515231;
    forced::multisigInputOk = true;
    forced::multisigInputCalls = 0;
    ms.vin[0].scriptSig = CScript() << valtype(3, 1);
    BOOST_CHECK(AreInputsStandard(CTransaction(ms), view, branch));
    BOOST_CHECK_EQUAL(forced::multisigInputCalls, 1);
    const valtype cut = {0x05, 0x01, 0x02};   // a push of five bytes that has two
    for (const CScript& bad : {CScript(cut.begin(), cut.end()), CScript() << OP_ADD, CScript() << valtype(3, 1) << OP_VERIFY << OP_VERIFY}) {
        forced::multisigInputCalls = 0;
        ms.vin[0].scriptSig = bad;
        BOOST_CHECK_MESSAGE(!AreInputsStandard(CTransaction(ms), view, branch), HexStr(bad.begin(), bad.end()));
        BOOST_CHECK_EQUAL(forced::multisigInputCalls, 0);
    }
}

// The pools of two blocks: valueDelta is the block's change, not the total.
BOOST_AUTO_TEST_CASE(rpc_transparent_pool_deltas)
{
    Switches s(true, false);
    const fs::path dir = fs::temp_directory_path() / fs::unique_path("pq-hooks-deltas-%%%%-%%%%");
    const auto field = [](const UniValue& arr, const std::string& id, const char* name) -> int64_t {
        for (size_t i = 0; i < arr.size(); i++)
            if (find_value(arr[i], "id").getValStr() == id) return find_value(arr[i], name).get_int64();
        return -1;
    };
    valuepools::Open(dir, true);
    BOOST_REQUIRE(valuepools::IsOpen());
    uint256 hGenesis = Params().GenesisBlock().GetHash(), h1 = uint256S("61"), h2 = uint256S("62");
    CBlockIndex iGenesis, i1, i2;
    iGenesis.phashBlock = &hGenesis;
    iGenesis.nHeight = 0;
    i1.phashBlock = &h1;
    i1.pprev = &iGenesis;
    i1.nHeight = 1;
    i2.phashBlock = &h2;
    i2.pprev = &i1;
    i2.nHeight = 2;
    CMutableTransaction cb = Tx(1, 0);
    cb.vin[0].prevout.SetNull();
    cb.vout = {CTxOut(500, Multisig()), CTxOut(30, PQPKH(FALCON))};
    CBlock b1, b2;
    b1.vtx.push_back(CTransaction(cb));
    cb.vout = {CTxOut(40, Multisig()), CTxOut(9, CScript() << OP_TRUE)};
    b2.vtx.push_back(CTransaction(cb));
    valuepools::BlockConnected(b1, CBlockUndo(), &i1);
    valuepools::BlockConnected(b2, CBlockUndo(), &i2);
    const UniValue j = valuepools::TransparentPoolsToJSON(&i2, true), plain = valuepools::TransparentPoolsToJSON(&i2, false);
    valuepools::Close();
    fs::remove_all(dir);
    BOOST_REQUIRE_MESSAGE(find_value(j, "monitored").get_bool(), j.write());
    const UniValue pools = find_value(j, "pools");
    BOOST_CHECK_EQUAL(field(pools, "pq_multisig", "chainValueZat"), 540);
    BOOST_CHECK_EQUAL(field(pools, "pq_multisig", "valueDeltaZat"), 40);
    BOOST_CHECK_EQUAL(field(pools, "transparent_pq", "chainValueZat"), 30);
    BOOST_CHECK_EQUAL(field(pools, "transparent_pq", "valueDeltaZat"), 0);
    BOOST_CHECK_EQUAL(field(pools, "transparent_ecc", "chainValueZat"), 9);
    BOOST_CHECK_EQUAL(field(pools, "transparent_ecc", "valueDeltaZat"), 9);
    BOOST_CHECK_EQUAL(find_value(find_value(j, "transparent"), "valueDeltaZat").get_int64(), 49);
    // Without deltas (getblockchaininfo): the totals only.
    for (size_t i = 0; i < find_value(plain, "pools").size(); i++) BOOST_CHECK(!find_value(plain, "pools")[i].exists("valueDeltaZat"));
    BOOST_CHECK_EQUAL(field(find_value(plain, "pools"), "pq_multisig", "chainValueZat"), 540);
}

// The scheme 3 amount of a record. Nothing on this line adds to it, so the running bound of ApplyBlock cannot be
// reached through it; a parent that holds one out of range is refused, and one in range is carried on unchanged.
// A stored record with such an amount (written by a 6.x line node) is read: the amount is part of transparent_pq and
// has no row in pq_by_scheme.
BOOST_AUTO_TEST_CASE(value_pool_scheme_3_amount)
{
    using namespace valuepools;
    Switches s(true, true);
    CMutableTransaction cb = Tx(1, 0);
    cb.vin[0].prevout.SetNull();
    cb.vout = {CTxOut(11, PQPKH(BONSAI)), CTxOut(13, Multisig()), CTxOut(7, PQPKH(FALCON)), CTxOut(17, CScript() << OP_TRUE)};
    CBlock block;
    block.vtx.push_back(CTransaction(cb));
    Record out;
    std::string err;
    for (const CAmount bad : {(CAmount)-1, -MAX_MONEY - 1, MAX_MONEY + 1}) {
        Record parent;
        parent.transparent = 1000;   // with -1 the derived ECC amount stays in range: only the amount itself is not
        parent.pq3 = bad;
        // As read from a version 2 record.
        CDataStream ss(SER_DISK, CLIENT_VERSION);
        ss << parent;
        Record read;
        ss >> read;
        BOOST_REQUIRE(read == parent && read.pq3 == bad);
        BOOST_CHECK(!read.IsSane());
        BOOST_CHECK(!ApplyBlock(read, block, CBlockUndo(), out, err));
        BOOST_CHECK_EQUAL(err, "the parent's record is out of range");
    }
    Record parent;
    parent.transparent = 100;
    parent.pq1 = 5;
    parent.pq2 = 7;
    parent.pq3 = 11;
    parent.multisig = 13;
    BOOST_REQUIRE(ApplyBlock(parent, block, CBlockUndo(), out, err));
    BOOST_CHECK_EQUAL(out.pq3, 11);   // the scheme 3 output of the block is plain transparent value here
    BOOST_CHECK_EQUAL(out.pq2, 14);
    BOOST_CHECK_EQUAL(out.multisig, 26);
    BOOST_CHECK_EQUAL(out.transparent, 148);

    const fs::path dir = fs::temp_directory_path() / fs::unique_path("pq-hooks-scheme3-%%%%-%%%%");
    uint256 hGenesis = Params().GenesisBlock().GetHash(), h1 = uint256S("61"), h2 = uint256S("62");
    CBlockIndex iGenesis, i1, i2;
    iGenesis.phashBlock = &hGenesis;
    iGenesis.nHeight = 0;
    i1.phashBlock = &h1;
    i1.pprev = &iGenesis;
    i1.nHeight = 1;
    i2.phashBlock = &h2;
    i2.pprev = &i1;
    i2.nHeight = 2;
    Record negative = parent;
    negative.pq3 = -1;
    {
        CDBWrapper db(dir, 1 << 20, false, true);
        BOOST_REQUIRE(db.Write(std::make_pair('r', h1), parent));
        BOOST_REQUIRE(db.Write(std::make_pair('r', h2), negative));
    }
    Open(dir, false);
    BOOST_REQUIRE(IsOpen());
    const std::optional<Record> got = GetRecord(&i1);
    const bool haveNegative = (bool)GetRecord(&i2);
    const UniValue j = TransparentPoolsToJSON(&i1, false);
    Close();
    fs::remove_all(dir);
    BOOST_REQUIRE(got);
    BOOST_CHECK(*got == parent);
    BOOST_CHECK(!haveNegative);   // out of range: treated as missing
    const auto zat = [](const UniValue& arr, const char* key, const std::string& id) -> int64_t {
        for (size_t i = 0; i < arr.size(); i++)
            if (find_value(arr[i], key).getValStr() == id) return find_value(arr[i], "chainValueZat").get_int64();
        return -1;
    };
    BOOST_CHECK_EQUAL(zat(find_value(j, "pools"), "id", "transparent_pq"), 23);
    BOOST_CHECK_EQUAL(zat(find_value(j, "pools"), "id", "transparent_ecc"), 100 - 23 - 13);
    const UniValue rows = find_value(j, "pq_by_scheme");
    BOOST_REQUIRE_EQUAL(rows.size(), 2U);   // today: the rows add up to 12, not to 23
    BOOST_CHECK_EQUAL(zat(rows, "pqscheme", "1"), 5);
    BOOST_CHECK_EQUAL(zat(rows, "pqscheme", "2"), 7);
}

// A store written with the forms switch off holds a multisig coin as plain transparent value. With the switch on, the
// spend of that coin is taken from a class that holds nothing: the block's record is refused, and that block and the
// blocks after it are not monitored. Today's answer; the rule for stores that exist is owed before the switch is set.
BOOST_AUTO_TEST_CASE(pool_store_written_with_the_switch_off)
{
    using namespace valuepools;
    CMutableTransaction cb = Tx(1, 0);
    cb.vin[0].prevout.SetNull();
    cb.vout = {CTxOut(40, Multisig()), CTxOut(60, CScript() << OP_TRUE)};
    CBlock funding, spending;
    funding.vtx.push_back(CTransaction(cb));
    CMutableTransaction spend = Tx(1, 0);
    spend.vout[0].nValue = 40;
    spending.vtx.push_back(CTransaction(spend));
    CBlockUndo undo;
    undo.vtxundo.resize(1);
    undo.vtxundo[0].vprevout.assign(1, CTxInUndo(CTxOut(40, Multisig())));

    const fs::path dir = fs::temp_directory_path() / fs::unique_path("pq-hooks-switch-%%%%-%%%%");
    uint256 hGenesis = Params().GenesisBlock().GetHash(), h1 = uint256S("61"), h2 = uint256S("62");
    CBlockIndex iGenesis, i1, i2;
    iGenesis.phashBlock = &hGenesis;
    iGenesis.nHeight = 0;
    i1.phashBlock = &h1;
    i1.pprev = &iGenesis;
    i1.nHeight = 1;
    i2.phashBlock = &h2;
    i2.pprev = &i1;
    i2.nHeight = 2;
    Record written, out;
    std::string err;
    Open(dir, true);
    BOOST_REQUIRE(IsOpen());
    {
        Switches off(false, false);
        BlockConnected(funding, CBlockUndo(), &i1);
        const std::optional<Record> r = GetRecord(&i1);
        BOOST_REQUIRE(r);
        written = *r;
        BOOST_CHECK(written.transparent == 100 && written.multisig == 0 && written.TransparentECC() == 100);
        // With the switch still off the spend is plain value moving.
        BOOST_REQUIRE(ApplyBlock(written, spending, undo, out, err));
        BOOST_CHECK(out == written);
    }
    {
        Switches on(true, false);
        BOOST_CHECK(!ApplyBlock(written, spending, undo, out, err));
        const std::string end = "a total leaves its range (transparent 100, pq 0+0+0, multisig -40,";
        BOOST_CHECK_MESSAGE(err.compare(0, end.size(), end) == 0, err);
        BlockConnected(spending, undo, &i2);
        BOOST_CHECK(GetRecord(&i1));
        BOOST_CHECK(!GetRecord(&i2));
        BOOST_CHECK(!find_value(TransparentPoolsToJSON(&i2, true), "monitored").get_bool());
    }
    Close();
    fs::remove_all(dir);
}

BOOST_AUTO_TEST_SUITE_END()
