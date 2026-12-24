// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

// Bonsai is not on this line: scheme 3 is never admitted and nothing verifies.

#include "chainparams.h"
#include "crypto/pq/bonsai.h"
#include "crypto/pq/scheme.h"
#include "main.h"
#include "policy/pqfeatures.h"
#include "script/interpreter.h"
#include "streams.h"
#include "test/data/pq_bonsai_vectors.json.h"
#include "utilstrencodings.h"

#include "test/test_bitcoin.h"

#include <boost/test/unit_test.hpp>

#include <map>

#include <univalue.h>

BOOST_FIXTURE_TEST_SUITE(pq_bonsai_tests, BasicTestingSetup)

typedef std::vector<unsigned char> valtype;

BOOST_AUTO_TEST_CASE(registry)
{
    BOOST_CHECK_EQUAL(pq::SCHEME_BONSAI, 0x03);
    BOOST_CHECK_EQUAL(pq::PubKeySize(pq::SCHEME_BONSAI), 40U);
    BOOST_CHECK_EQUAL(pq::SigSize(pq::SCHEME_BONSAI), 7812U);
    for (int s = 0; s < 256; s++) BOOST_CHECK_EQUAL(pq::IsPlainScheme((uint8_t)s), s >= 1 && s <= 3);
    BOOST_CHECK(!pq::IsKnownScheme(pq::SCHEME_BONSAI));   // no vault owner, tag or channel
}

BOOST_AUTO_TEST_CASE(not_built)
{
    BOOST_CHECK(!pq::BonsaiBuilt());
    valtype out{1};
    std::string error;
    BOOST_CHECK(!pq::BonsaiVerify(valtype(40), uint256(), valtype(7812)));
    BOOST_CHECK(!pq::Verify(pq::SCHEME_BONSAI, valtype(40), valtype(7812), uint256()));
    BOOST_CHECK(!pq::BonsaiKeyGen(valtype(pq::BONSAI_SEED_SIZE), pq::BonsaiMode::REGULAR, out));
    BOOST_CHECK(!pq::BonsaiSign(valtype(pq::BONSAI_SEED_SIZE), pq::BonsaiMode::REGULAR, uint256(), out, error));
    BOOST_CHECK(out.empty() && !error.empty());
    const CScript spk = CScript() << valtype(32, 1) << OP_3 << OP_CHECKPQSIG;
    CMutableTransaction m;
    m.vin.resize(1);
    BOOST_CHECK(!HasPQBonsaiInput(CTransaction(m), {CTxOut(1, spk)}));
    // No height admits it.
    Consensus::Params p = Params(CBaseChainParams::REGTEST).GetConsensus();
    p.vUpgrades[Consensus::UPGRADE_PQREADY].nActivationHeight = 10;
    for (const int h : {0, 10, 510400, 4000000}) {
        BOOST_CHECK(!IsPQBonsaiActive(p, h));
        BOOST_CHECK(!(GetVaultScriptFlags(h, p) & SCRIPT_VERIFY_PQ_BONSAI));
        BOOST_CHECK(!IsPQCoinbaseScript(p, h, spk));
        BOOST_CHECK(!IsPQCoinbaseSchemeUnusable(p, h, spk));
    }
}

BOOST_AUTO_TEST_CASE(refused_with_and_without_the_flag)
{
    // A well-formed check of the scheme fails the script; it does not push false for the OP_NOT.
    CScript s;
    for (int i = 0; i < 15; i++) s << valtype(520, 1);
    s << valtype(13, 1) << OP_16 << valtype(40, 1) << OP_1 << valtype(32, 1) << OP_3 << OP_CHECKPQSIG << OP_NOT;
    const unsigned int pq = SCRIPT_VERIFY_PQ | SCRIPT_VERIFY_PQ_FALCON | SCRIPT_VERIFY_VAULT;
    for (const unsigned int flags : {pq, pq | SCRIPT_VERIFY_PQ_BONSAI}) {
        std::vector<valtype> stack;
        ScriptError err = SCRIPT_ERR_OK;
        BOOST_CHECK(!EvalScript(stack, s, flags, BaseSignatureChecker(), 1, &err));
        BOOST_CHECK_EQUAL(err, SCRIPT_ERR_PQ_SCHEME);
    }
}

BOOST_AUTO_TEST_CASE(every_vector_that_needs_bonsai_is_refused)
{
    // The vectors of the line that has Bonsai, evaluated as this line evaluates them.
    const std::map<std::string, unsigned int> names = {{"P2SH", SCRIPT_VERIFY_P2SH}, {"CHECKLOCKTIMEVERIFY", SCRIPT_VERIFY_CHECKLOCKTIMEVERIFY},
        {"CHECKSEQUENCEVERIFY", SCRIPT_VERIFY_CHECKSEQUENCEVERIFY}, {"VAULT", SCRIPT_VERIFY_VAULT}, {"PQ", SCRIPT_VERIFY_PQ},
        {"PQ_FALCON", SCRIPT_VERIFY_PQ_FALCON}, {"PQ_BONSAI", SCRIPT_VERIFY_PQ_BONSAI}, {"STRICTENC", SCRIPT_VERIFY_STRICTENC},
        {"MINIMALDATA", SCRIPT_VERIFY_MINIMALDATA}};
    UniValue doc;
    BOOST_REQUIRE(doc.read(std::string(json_tests::pq_bonsai_vectors, json_tests::pq_bonsai_vectors + sizeof(json_tests::pq_bonsai_vectors))));
    const std::string refused = ScriptErrorString(SCRIPT_ERR_PQ_SCHEME);
    int need = 0, valid = 0, other = 0;
    for (const UniValue& row : doc["spends"].getValues()) {
        const std::string name = row["name"].get_str(), want = row["result"].get_str();
        unsigned int flags = 0;
        for (const UniValue& f : row["flags"].getValues()) flags |= names.at(f.get_str());
        CDataStream ss(ParseHex(row["tx"].get_str()), SER_NETWORK, PROTOCOL_VERSION);
        CTransaction tx;
        ss >> tx;
        const unsigned int nIn = row["nIn"].get_int();
        const UniValue& coin = row["spent"][nIn];
        const valtype spk = ParseHex(coin["script"].get_str()), sig = ParseHex(row["scriptSig"].get_str());
        const auto verify = [&](unsigned int f) {
            ScriptError err = SCRIPT_ERR_UNKNOWN_ERROR;
            const PrecomputedTransactionData txdata(tx);
            const bool ok = VerifyScript(CScript(sig.begin(), sig.end()), CScript(spk.begin(), spk.end()), f,
                                         TransactionSignatureChecker(&tx, nIn, coin["value"].get_int64(), txdata), std::stoul(row["branchId"].get_str(), nullptr, 16), &err);
            BOOST_CHECK_EQUAL(ok, err == SCRIPT_ERR_OK);
            return ok ? std::string() : std::string(ScriptErrorString(err));
        };
        if (!(flags & SCRIPT_VERIFY_PQ_BONSAI)) {
            BOOST_CHECK_EQUAL(verify(flags), want);
            other++;
            continue;
        }
        need++;
        valid += want.empty();
        // The flag, which this line never sets, changes nothing.
        const std::string got = verify(flags & ~SCRIPT_VERIFY_PQ_BONSAI);
        BOOST_CHECK_EQUAL(verify(flags), got);
        BOOST_CHECK_MESSAGE(!got.empty(), name);
        if (want.empty()) BOOST_CHECK_EQUAL(got, refused);
    }
    BOOST_CHECK_EQUAL(need, 38);
    BOOST_CHECK_EQUAL(valid, 13);
    BOOST_CHECK_EQUAL(other, 3);
}

BOOST_AUTO_TEST_SUITE_END()
