// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

// Falcon multisig outside consensus, as this node is built: what is not switched on answers as before, the value-pool
// record keeps its stored form, and a spend that relay holds back is not announced. Bonsai, which this line never has.

#include "base58.h"
#include "chainparams.h"
#include "clientversion.h"
#include "coins.h"
#include "crypto/pq/bonsai.h"
#include "crypto/pq/scheme.h"
#include "key_io.h"
#include "main.h"
#include "net.h"
#include "policy/policy.h"
#include "policy/pqfeatures.h"
#include "policy/pqmultisigpolicy.h"
#include "policy/pqsharedpolicy.h"
#include "protocol.h"
#include "rpc/client.h"
#include "script/pqmultisig.h"
#include "script/standard.h"
#include "streams.h"
#include "test/test_bitcoin.h"
#include "txmempool.h"
#include "utilstrencodings.h"
#include "valuepools.h"

#include <boost/test/unit_test.hpp>

#include <set>

typedef std::vector<unsigned char> valtype;

namespace {

const int NEVER = Consensus::NetworkUpgrade::NO_ACTIVATION_HEIGHT;
const uint8_t SLH = pq::SCHEME_SLH_DSA_SHA2_128S, FALCON = pq::SCHEME_FN_DSA_512, BONSAI = pq::SCHEME_BONSAI;
const uint256 HASH = uint256S("1122334455667788990011223344556677889900112233445566778899001122");

CScript PQPKH(uint8_t scheme) { return CScript() << valtype(HASH.begin(), HASH.end()) << (int64_t)scheme << OP_CHECKPQSIG; }
CScript Multisig() { return CScript() << valtype(HASH.begin(), HASH.end()) << OP_2 << OP_CHECKPQMULTISIG; }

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

/** The transaction ids of every inv message in the node's send queue, which is then emptied. */
std::set<uint256> SentInv(CNode& node)
{
    std::set<uint256> ids;
    for (const CSerializeData& msg : node.vSendMsg) {
        if (std::string(msg.begin() + MESSAGE_START_SIZE, msg.begin() + MESSAGE_START_SIZE + 3) != "inv") continue;
        CDataStream s(msg.begin() + CMessageHeader::HEADER_SIZE, msg.end(), SER_NETWORK, PROTOCOL_VERSION);
        std::vector<CInv> inv;
        s >> inv;
        for (const CInv& i : inv) ids.insert(i.hash);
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

std::string Hex(const valuepools::Record& r)
{
    CDataStream ss(SER_DISK, CLIENT_VERSION);
    ss << r;
    return HexStr(ss.begin(), ss.end());
}

bool Read(const std::string& hex, valuepools::Record& r)
{
    const valtype bytes = ParseHex(hex);
    CDataStream ss(bytes, SER_DISK, CLIENT_VERSION);
    try {
        ss >> r;
    } catch (const std::exception&) {
        return false;
    }
    return ss.empty();
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(pq_forms_tests, RegtestSetup)

// Until the features fill them: no new script type, address, index type or pool class.
BOOST_AUTO_TEST_CASE(not_switched_on)
{
    BOOST_CHECK(PQMultisigBuilt());          // the consensus rule
    BOOST_CHECK(!PQMultisigFormsBuilt());    // everything else of Falcon multisig
    BOOST_CHECK(!pq::BonsaiBuilt());

    txnouttype type;
    std::vector<valtype> sol;
    CTxDestination dest;
    uint256 hash;
    for (const CScript& s : {Multisig(), PQPKH(BONSAI)}) {
        BOOST_CHECK(!Solver(s, type, sol) && type == TX_NONSTANDARD);
        BOOST_CHECK(!ExtractDestination(s, dest));
        BOOST_CHECK_EQUAL(s.GetType(), CScript::UNKNOWN);
        BOOST_CHECK(s.AddressHash() == uint160());
        BOOST_CHECK(valuepools::ClassifyTransparentScript(s).cls == valuepools::PoolClass::TRANSPARENT_ECC);
        BOOST_CHECK_EQUAL(CTxOut(0, s).GetDustThreshold(::minRelayTxFee), GetPQDustThreshold(CTxOut(0, s), ::minRelayTxFee));
    }
    BOOST_CHECK(!MatchPQMultisig(Multisig(), hash));
    BOOST_CHECK(GetScriptForPQKey(CPQKeyID(BONSAI, HASH)).empty());
    BOOST_CHECK(GetScriptForDestination(CPQKeyID(BONSAI, HASH)).empty());
    BOOST_CHECK_EQUAL(PQSpendInputSize(BONSAI), 0U);
    const CPubKey server(ParseHex("0279be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"));
    BOOST_CHECK(GetScriptForPQChannel(CPQKeyID(BONSAI, HASH), server, 3000000).empty());
    BOOST_CHECK(!GetScriptForPQChannel(CPQKeyID(FALCON, HASH), server, 3000000).empty());

    // REJECTED as before: an rqb and an rqk address.
    KeyIO keyIO(Params());
    valtype bonsaiData = {0x4C, 0x54, 0x77}, multisigData = {0x4C, 0x55, 0x84};
    bonsaiData.insert(bonsaiData.end(), HASH.begin(), HASH.end());
    multisigData.insert(multisigData.end(), HASH.begin(), HASH.end());
    for (const valtype& data : {bonsaiData, multisigData}) {
        const std::string address = EncodeBase58Check(data);
        BOOST_CHECK_EQUAL(address.substr(0, 3), data == bonsaiData ? "rqb" : "rqk");
        BOOST_CHECK(!IsValidDestination(keyIO.DecodeDestination(address)));
        BOOST_CHECK(!IsValidPaymentAddress(keyIO.DecodePaymentAddress(address)));
    }
    BOOST_CHECK_EQUAL(keyIO.EncodeDestination(CPQKeyID(BONSAI, HASH)), "");
    BOOST_CHECK_EQUAL(keyIO.EncodeDestination(CPQMultisigID(FALCON, HASH)), "");

    // Relay policy, at a height where every feature is usable: outputs, inputs, sigops.
    for (auto idx : {Consensus::UPGRADE_OVERWINTER, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_PQREADY}) UpdateNetworkUpgradeParameters(idx, 50);
    UpdateRegtestPQFeatures(60, 0);
    for (const CScript& s : {Multisig(), PQPKH(BONSAI)}) {
        CMutableTransaction m = Tx(1, 0);
        m.vout[0] = CTxOut(COIN, s);
        std::string why;
        BOOST_CHECK(!IsStandardTx(CTransaction(m), why, Params(), 101));
        BOOST_CHECK_EQUAL(why, "scriptpubkey");
    }
    CCoinsView base;
    CCoinsViewCache view(&base);
    CMutableTransaction fund = Tx(1, 1);
    fund.vout = {CTxOut(5000, Multisig()), CTxOut(5000, PQPKH(FALCON)), CTxOut(5000, PQPKH(FALCON))};
    const CTransaction fundTx(fund);
    view.ModifyCoins(fundTx.GetHash())->FromTx(fundTx, 1);
    CMutableTransaction spend = Tx(3, 0);
    for (size_t i = 0; i < 3; i++) spend.vin[i].prevout = COutPoint(fundTx.GetHash(), i);
    BOOST_CHECK(PQSharedPolicyRoles(CTransaction(spend), view).empty());
    BOOST_CHECK(!AreInputsStandard(CTransaction(spend), view, 0x50515231));
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CTransaction(spend), view), 40U);   // two Falcon coins; the multisig coin counts 0
    BOOST_CHECK_EQUAL(GetPQSigOpCount(Multisig()), 0U);
    BOOST_CHECK_EQUAL(GetPQSigOpCount(CScript() << OP_CHECKPQMULTISIG << OP_CHECKPQSIG), 20U);
    BOOST_CHECK_EQUAL(PQMultisigOpcodeSigOps(), 0U);
    BOOST_CHECK_EQUAL(PQMultisigInputSigOps(CScript() << OP_1), 0U);
    BOOST_CHECK_EQUAL(PQMultisigDustInputSize(), 0U);
    BOOST_CHECK(!IsStandardPQMultisigInput({}));
    for (auto idx : {Consensus::UPGRADE_PQREADY, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_OVERWINTER}) UpdateNetworkUpgradeParameters(idx, NEVER);
}

// The stored record: the bytes of a record without the two new amounts are those of 6.25.0-beta6.
BOOST_AUTO_TEST_CASE(value_pool_record_versions)
{
    using valuepools::Record;
    Record r;
    r.transparent = 1000; r.pq1 = 1; r.pq2 = 2; r.channel = 3; r.vault = 40; r.intent = 50; r.vaultYed = 6; r.intentYed = 7;
    // version 1, then eight VARINTs: 1000 is 86 68.
    const std::string v1 = "01" "8668" "01" "02" "03" "28" "32" "06" "07";
    BOOST_CHECK_EQUAL(Hex(r), v1);
    BOOST_CHECK_EQUAL(Hex(Record()), "010000000000000000");
    Record back;
    BOOST_CHECK(Read(v1, back) && back == r && back.pq3 == 0 && back.multisig == 0);

    // Version 2 as soon as one of the two is not 0, and back to version 1 when both are 0 again.
    for (const int which : {0, 1, 2}) {
        Record n = r;
        if (which != 1) n.pq3 = 8;
        if (which != 0) n.multisig = 9;
        const std::string v2 = "02" "8668" "01" "02" "03" "28" "32" "06" "07" + std::string(which != 1 ? "08" : "00") + (which != 0 ? "09" : "00");
        BOOST_CHECK_EQUAL(Hex(n), v2);
        Record got;
        got.pq3 = got.multisig = 77;
        BOOST_CHECK(Read(v2, got) && got == n);
        BOOST_CHECK(got != r);
        n.pq3 = n.multisig = 0;
        BOOST_CHECK_EQUAL(Hex(n), v1);
    }
    // A version 1 record read into a record that held the new amounts clears them.
    back.pq3 = back.multisig = 5;
    BOOST_CHECK(Read(v1, back) && back == r);
    // Version 2 with both 0 is read; no other version is, and neither is a record cut short or with bytes left over.
    BOOST_CHECK(Read("02" "8668" "01" "02" "03" "28" "32" "06" "07" "00" "00", back) && back == r);
    for (const char* bad : {"00" "8668" "01" "02" "03" "28" "32" "06" "07",
                            "03" "8668" "01" "02" "03" "28" "32" "06" "07",
                            "03" "8668" "01" "02" "03" "28" "32" "06" "07" "00" "00",
                            "02" "8668" "01" "02" "03" "28" "32" "06" "07",
                            "02" "8668" "01" "02" "03" "28" "32" "06" "07" "08",
                            "01" "8668" "01" "02" "03" "28" "32" "06" "07" "08" "09",
                            "01" "8668" "01" "02" "03" "28" "32" "06"})
        BOOST_CHECK_MESSAGE(!Read(bad, back), bad);

    // The new amounts are part of the sums and of the range test.
    Record s = r;
    s.pq3 = 100;
    s.multisig = 200;
    BOOST_CHECK_EQUAL(s.TransparentPQ(), 103);
    BOOST_CHECK_EQUAL(s.TransparentECC(), 1000 - 103 - 200 - 3 - 40 - 50);
    BOOST_CHECK(s.IsSane());
    s.multisig = 1000;
    BOOST_CHECK(!s.IsSane());   // more than the transparent total
    s.multisig = 0;
    s.pq3 = -1;
    BOOST_CHECK(!s.IsSane());
    s.pq3 = 0;
    s.multisig = -1;
    BOOST_CHECK(!s.IsSane());
}

// The argument table of ycash-cli: exactly these arguments of the multisig calls are read as JSON, the others as strings.
BOOST_AUTO_TEST_CASE(multisig_call_arguments)
{
    const std::pair<const char*, std::set<int>> calls[] = {
        {"pqmultisig_create", {0, 1}}, {"pqmultisig_newkey", {}}, {"pqmultisig_getkey", {}}, {"pqmultisig_import", {2, 3, 4}},
        {"pqmultisig_list", {}}, {"pqmultisig_newtx", {1, 2}}, {"pqmultisig_decode", {}}, {"pqmultisig_sign", {}},
        {"pqmultisig_combine", {0}}, {"pqmultisig_finalize", {1}}};
    for (const auto& [name, json] : calls) {
        const UniValue v = RPCConvertValues(name, {"7", "7", "7", "7", "7"});
        BOOST_REQUIRE_EQUAL(v.size(), 5U);
        for (int i = 0; i < 5; i++) BOOST_CHECK_MESSAGE(v[i].isNum() == (json.count(i) == 1), name << " " << i);
    }
}

// A spend the pool holds and the next block's relay rule refuses: no inv, no answer to mempool, no answer to getdata.
BOOST_AUTO_TEST_CASE(held_back_transaction_is_not_announced)
{
    // With every switch of the forms off: this relay rule asks the consensus rule's switch, as on the 6.x node line.
    BOOST_CHECK(!PQMultisigFormsBuilt() && !pq::BonsaiBuilt() && PQMultisigBuilt());
    for (auto idx : {Consensus::UPGRADE_OVERWINTER, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_PQREADY}) UpdateNetworkUpgradeParameters(idx, 1);
    LOCK(cs_main);
    BOOST_REQUIRE_EQUAL(chainActive.Height(), 0);   // the next block is 1
    CMutableTransaction fund = Tx(1, 1);
    fund.vout = {CTxOut(COIN, CScript() << OP_CHECKPQMULTISIG), CTxOut(COIN, CScript() << OP_NOP)};
    const CTransaction fundTx(fund);
    pcoinsTip->ModifyCoins(fundTx.GetHash())->FromTx(fundTx, 1);
    CMutableTransaction form = Tx(1, 0), plain = Tx(1, 0);
    form.vin[0].prevout = COutPoint(fundTx.GetHash(), 0);
    plain.vin[0].prevout = COutPoint(fundTx.GetHash(), 1);
    form.nExpiryHeight = plain.nExpiryHeight = 0;
    const CTransaction formTx(form), plainTx(plain);
    TestMemPoolEntryHelper entry;
    const auto addBoth = [&] {
        mempool.addUnchecked(formTx.GetHash(), entry.BranchId(0x50515231).Time(GetTime()).FromTx(form));
        mempool.addUnchecked(plainTx.GetHash(), entry.BranchId(0x50515231).Time(GetTime()).FromTx(plain));
    };
    addBoth();
    const std::set<uint256> bothIds = {formTx.GetHash(), plainTx.GetHash()}, plainOnly = {plainTx.GetHash()};

    CAddress addr(CService(CNetAddr("10.0.0.1"), 8233));
    // First use at 2: tip 0 is below tip H_U - 1. Then first use at 1: the same tip is H_U - 1.
    for (const int use : {2, 1, 2}) {
        UpdateRegtestPQFeatures(use, 0);
        const Consensus::Params& p = Params().GetConsensus();
        BOOST_CHECK_EQUAL(PQFeatureRelayRefusal(formTx, CCoinsViewMemPool(pcoinsTip, mempool), p, 1).value_or(""), use == 2 ? "pq-multisig-not-yet" : "");
        const std::set<uint256>& expected = use == 2 ? plainOnly : bothIds;

        // The answer to "mempool".
        CNode asks(INVALID_SOCKET, addr, "", true);
        asks.nVersion = PROTOCOL_VERSION;
        asks.fRelayTxes = true;
        CMessageHeader hdr(Params().MessageStart(), "mempool", 0);
        const uint256 empty = Hash(BEGIN(hdr), BEGIN(hdr));
        memcpy(&hdr.nChecksum, &empty, sizeof(hdr.nChecksum));
        CDataStream msg(SER_NETWORK, PROTOCOL_VERSION);
        msg << hdr;
        {
            LOCK(asks.cs_vRecvMsg);
            BOOST_REQUIRE(asks.ReceiveMsgBytes(&msg[0], msg.size()));
            ProcessMessages(Params(), &asks);
        }
        BOOST_CHECK(SentInv(asks) == expected);

        // An announcement, as RelayTransaction and the wallet's repeat queue it.
        CNode peer(INVALID_SOCKET, addr, "", true);
        peer.nVersion = PROTOCOL_VERSION;
        peer.fRelayTxes = true;
        peer.PushInventory(CInv(MSG_TX, formTx.GetHash()));
        peer.PushInventory(CInv(MSG_TX, plainTx.GetHash()));
        SendMessages(p, &peer, true);
        BOOST_CHECK(SentInv(peer) == expected);

        // getdata: from the pool, from the relay store while the pool has the transaction, and from the store alone.
        for (const bool stored : {false, true}) {
            for (const bool pooled : {true, false}) {
                if (!stored && !pooled) continue;
                {
                    LOCK(cs_mapRelay);
                    mapRelay.clear();
                    for (const CTransaction* tx : {&formTx, &plainTx}) {
                        CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
                        ss << *tx;
                        if (stored) mapRelay.insert(std::make_pair(CInv(MSG_TX, tx->GetHash()), ss));
                    }
                }
                if (!pooled) mempool.clear();
                peer.vRecvGetData = {CInv(MSG_TX, formTx.GetHash()), CInv(MSG_TX, plainTx.GetHash())};
                SentCommands(peer);
                ProcessMessages(Params(), &peer);
                const std::multiset<std::string> cmds = SentCommands(peer);
                BOOST_CHECK_MESSAGE(cmds.count("tx") == (use == 2 ? 1U : 2U), use << stored << pooled << " tx " << cmds.count("tx"));
                BOOST_CHECK_MESSAGE(cmds.count("notfound") == (use == 2 ? 1U : 0U), use << stored << pooled << " notfound " << cmds.count("notfound"));
                if (!pooled) addBoth();
            }
        }
    }
    mapRelay.clear();
    mempool.clear();
    for (auto idx : {Consensus::UPGRADE_PQREADY, Consensus::UPGRADE_SAPLING, Consensus::UPGRADE_OVERWINTER}) UpdateNetworkUpgradeParameters(idx, NEVER);
}

// Text that is no key and no address: each decoder answers "invalid", and cleanses no buffer that was never
// allocated (memset on a null pointer; the sanitizer run of the pq_* suites watches this case).
BOOST_AUTO_TEST_CASE(decoders_of_text_that_is_no_key)
{
    KeyIO keyIO(Params());
    for (const std::string& bad : {std::string(), std::string("!"), std::string("rqk"), std::string("0OIl"), std::string("secret-extended-key-regtest1")}) {
        BOOST_CHECK_MESSAGE(!keyIO.DecodeSecret(bad).IsValid(), bad);
        BOOST_CHECK_MESSAGE(!IsValidPaymentAddress(keyIO.DecodePaymentAddress(bad)), bad);
        BOOST_CHECK_MESSAGE(!IsValidSpendingKey(keyIO.DecodeSpendingKey(bad)), bad);
        BOOST_CHECK_MESSAGE(!IsValidViewingKey(keyIO.DecodeViewingKey(bad)), bad);
        BOOST_CHECK_MESSAGE(keyIO.DecodeIVK(bad).IsNull(), bad);
        BOOST_CHECK_MESSAGE(!IsValidDestination(keyIO.DecodeDestination(bad)), bad);
    }
}

BOOST_AUTO_TEST_SUITE_END()
