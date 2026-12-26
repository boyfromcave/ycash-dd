// Copyright (c) 2014-2016 The Bitcoin Core developers
// Copyright (c) 2016-2018 The Zcash developers
// Copyright (c) 2026 The Ycash developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://www.opensource.org/licenses/mit-license.php .

#include <key_io.h>

#include <base58.h>
#include <bech32.h>
#include <script/script.h>
#include <utilstrencodings.h>


#include "chainparams.h"
#include "crypto/pq/scheme.h"
#include "script/pqmultisig.h"

#include <assert.h>
#include <string.h>
#include <algorithm>
#include <variant>

const PQAddressVersions& PlainPQAddressVersions(const std::string& networkID)
{
    // D-9 (quantum spec §4): each the lowest 3-byte version that renders its prefix for every key hash and
    // checksum at 53 characters, proved by the workspace's scripts/pq_addr_prefix.py.
    static const PQAddressVersions main = {
        {pq::SCHEME_FN_DSA_512, {0x4D, 0xDD, 0x04}},          // "sqf…"
        {pq::SCHEME_SLH_DSA_SHA2_128S, {0x4D, 0xDE, 0x6A}}};  // "sqs…"
    static const PQAddressVersions test = {
        {pq::SCHEME_FN_DSA_512, {0x4F, 0x65, 0x19}},          // "tqf…"
        {pq::SCHEME_SLH_DSA_SHA2_128S, {0x4F, 0x66, 0x7F}}};  // "tqs…"
    static const PQAddressVersions regtest = {
        {pq::SCHEME_FN_DSA_512, {0x4C, 0x54, 0xEF}},          // "rqf…"
        {pq::SCHEME_SLH_DSA_SHA2_128S, {0x4C, 0x56, 0x55}}};  // "rqs…"
    static const PQAddressVersions none;
    if (networkID == "main") return main;
    if (networkID == "test") return test;
    if (networkID == "regtest") return regtest;
    return none;
}

std::vector<unsigned char> PQMultisigAddressVersion(const std::string& networkID)
{
    if (networkID == "main") return {0x4D, 0xDD, 0x99};
    if (networkID == "test") return {0x4F, 0x65, 0xAE};
    if (networkID == "regtest") return {0x4C, 0x55, 0x84};
    return {};
}

namespace {
std::vector<unsigned char> MultisigVersionIfBuilt(const CChainParams& chain)
{
    return PQMultisigFormsBuilt() ? PQMultisigAddressVersion(chain.NetworkIDString()) : std::vector<unsigned char>();
}

std::string EncodeVersionedHash(const std::vector<unsigned char>& version, const uint256& hash)
{
    if (version.empty()) return {};
    std::vector<unsigned char> data = version;
    data.insert(data.end(), hash.begin(), hash.end());
    return EncodeBase58Check(data);
}

bool DecodeVersionedHash(const std::vector<unsigned char>& data, const std::vector<unsigned char>& version, uint256& hash)
{
    if (version.empty() || data.size() != version.size() + 32 || !std::equal(version.begin(), version.end(), data.begin())) return false;
    hash = uint256(std::vector<unsigned char>(data.begin() + version.size(), data.end()));
    return true;
}
} // namespace

std::string EncodePQAddress(const CPQKeyID& id, const PQAddressVersions& versions)
{
    if (!pq::IsKnownScheme(id.scheme)) return {};
    const auto it = versions.find(id.scheme);
    if (it == versions.end() || it->second.empty()) return {};
    std::vector<unsigned char> data = it->second;
    data.insert(data.end(), id.hash.begin(), id.hash.end());
    return EncodeBase58Check(data);
}

bool DecodePQAddressData(const std::vector<unsigned char>& data, const PQAddressVersions& versions, CPQKeyID& id)
{
    for (const auto& [scheme, ver] : versions) {
        if (ver.empty() || data.size() != ver.size() + 32 || !std::equal(ver.begin(), ver.end(), data.begin()))
            continue;
        if (!pq::IsKnownScheme(scheme)) return false;
        id = CPQKeyID(scheme, uint256(std::vector<unsigned char>(data.begin() + ver.size(), data.end())));
        return true;
    }
    return false;
}

bool DecodePQAddress(const std::string& str, const PQAddressVersions& versions, CPQKeyID& id)
{
    std::vector<unsigned char> data;
    return DecodeBase58Check(str, data) && DecodePQAddressData(data, versions, id);
}

bool DecodeLegacyPQAddress(const std::string& str, const std::string& networkID, bool yed, CPQKeyID& id)
{
    std::vector<unsigned char> ver;   // the pre-D-9 2-byte versions (D-Q-20; quantum spec §4 before D-9)
    if (networkID == "main") ver = yed ? std::vector<unsigned char>{0x56, 0xAB} : std::vector<unsigned char>{0x4D, 0xD9};
    if (networkID == "test") ver = yed ? std::vector<unsigned char>{0x57, 0x1E} : std::vector<unsigned char>{0x4F, 0x61};
    if (networkID == "regtest") ver = yed ? std::vector<unsigned char>{0x57, 0x10} : std::vector<unsigned char>{0x4C, 0x51};
    std::vector<unsigned char> data;
    if (ver.empty() || !DecodeBase58Check(str, data) || data.size() != ver.size() + 1 + 32 ||
        !std::equal(ver.begin(), ver.end(), data.begin()) || !pq::IsKnownScheme(data[ver.size()]))
        return false;
    id = CPQKeyID(data[ver.size()], uint256(std::vector<unsigned char>(data.begin() + ver.size() + 1, data.end())));
    return true;
}

namespace
{
class DestinationEncoder
{
private:
    const KeyConstants& keyConstants;

public:
    DestinationEncoder(const KeyConstants& keyConstants) : keyConstants(keyConstants) {}

    std::string operator()(const CKeyID& id) const
    {
        std::vector<unsigned char> data = keyConstants.Base58Prefix(KeyConstants::PUBKEY_ADDRESS);
        data.insert(data.end(), id.begin(), id.end());
        return EncodeBase58Check(data);
    }

    std::string operator()(const CScriptID& id) const
    {
        std::vector<unsigned char> data = keyConstants.Base58Prefix(KeyConstants::SCRIPT_ADDRESS);
        data.insert(data.end(), id.begin(), id.end());
        return EncodeBase58Check(data);
    }

    // A PQ destination renders as its plain-YEC PQ address (D-Q-20, D-9): Base58Check(version || keyHash), the
    // 3-byte version naming network and scheme ("sqf…"/"sqs…" main, "tqf…"/"tqs…" test, "rqf…"/"rqs…" regtest),
    // 53 characters, the same TX_PQPKH script a PQ YED address names. DecodeDestination takes it back
    // (chain-wide), and a wallet name record of a PQ address round-trips through these two. "" for an
    // unknown network or scheme.
    std::string operator()(const CPQKeyID& id) const
    {
        const CChainParams* chain = dynamic_cast<const CChainParams*>(&keyConstants);
        if (!chain) return {};
        return EncodePQAddress(id, PlainPQAddressVersions(chain->NetworkIDString()));
    }

    // "sqk…"/"tqk…"/"rqk…"; "" while !PQMultisigFormsBuilt(), for an unknown network or a scheme but 0x02.
    std::string operator()(const CPQMultisigID& id) const
    {
        const CChainParams* chain = dynamic_cast<const CChainParams*>(&keyConstants);
        if (!chain || id.scheme != pq::SCHEME_FN_DSA_512) return {};
        return EncodeVersionedHash(MultisigVersionIfBuilt(*chain), id.hash);
    }

    std::string operator()(const CNoDestination& no) const { return {}; }
};

class PaymentAddressEncoder
{
private:
    const KeyConstants& keyConstants;

public:
    PaymentAddressEncoder(const KeyConstants& keyConstants) : keyConstants(keyConstants) {}

    std::string operator()(const libzcash::SproutPaymentAddress& zaddr) const
    {
        CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
        ss << zaddr;
        std::vector<unsigned char> data = keyConstants.Base58Prefix(KeyConstants::ZCPAYMENT_ADDRESS);
        data.insert(data.end(), ss.begin(), ss.end());
        return EncodeBase58Check(data);
    }

    std::string operator()(const libzcash::SaplingPaymentAddress& zaddr) const
    {
        CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
        ss << zaddr;
        // ConvertBits requires unsigned char, but CDataStream uses char
        std::vector<unsigned char> seraddr(ss.begin(), ss.end());
        std::vector<unsigned char> data;
        // See calculation comment below
        data.reserve((seraddr.size() * 8 + 4) / 5);
        ConvertBits<8, 5, true>([&](unsigned char c) { data.push_back(c); }, seraddr.begin(), seraddr.end());
        return bech32::Encode(keyConstants.Bech32HRP(KeyConstants::SAPLING_PAYMENT_ADDRESS), data);
    }

    std::string operator()(const libzcash::InvalidEncoding& no) const { return {}; }
};

class ViewingKeyEncoder
{
private:
    const KeyConstants& keyConstants;

public:
    ViewingKeyEncoder(const KeyConstants& keyConstants) : keyConstants(keyConstants) {}

    std::string operator()(const libzcash::SproutViewingKey& vk) const
    {
        CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
        ss << vk;
        std::vector<unsigned char> data = keyConstants.Base58Prefix(KeyConstants::ZCVIEWING_KEY);
        data.insert(data.end(), ss.begin(), ss.end());
        std::string ret = EncodeBase58Check(data);
        memory_cleanse(data.data(), data.size());
        return ret;
    }

    std::string operator()(const libzcash::SaplingExtendedFullViewingKey& extfvk) const
    {
        CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
        ss << extfvk;
        // ConvertBits requires unsigned char, but CDataStream uses char
        std::vector<unsigned char> serkey(ss.begin(), ss.end());
        std::vector<unsigned char> data;
        // See calculation comment below
        data.reserve((serkey.size() * 8 + 4) / 5);
        ConvertBits<8, 5, true>([&](unsigned char c) { data.push_back(c); }, serkey.begin(), serkey.end());
        std::string ret = bech32::Encode(keyConstants.Bech32HRP(KeyConstants::SAPLING_EXTENDED_FVK), data);
        memory_cleanse(serkey.data(), serkey.size());
        memory_cleanse(data.data(), data.size());
        return ret;
    }

    std::string operator()(const libzcash::InvalidEncoding& no) const { return {}; }
};

class SpendingKeyEncoder
{
private:
    const KeyConstants& keyConstants;

public:
    SpendingKeyEncoder(const KeyConstants& keyConstants) : keyConstants(keyConstants) {}

    std::string operator()(const libzcash::SproutSpendingKey& zkey) const
    {
        CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
        ss << zkey;
        std::vector<unsigned char> data = keyConstants.Base58Prefix(KeyConstants::ZCSPENDING_KEY);
        data.insert(data.end(), ss.begin(), ss.end());
        std::string ret = EncodeBase58Check(data);
        memory_cleanse(data.data(), data.size());
        return ret;
    }

    std::string operator()(const libzcash::SaplingExtendedSpendingKey& zkey) const
    {
        CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
        ss << zkey;
        // ConvertBits requires unsigned char, but CDataStream uses char
        std::vector<unsigned char> serkey(ss.begin(), ss.end());
        std::vector<unsigned char> data;
        // See calculation comment below
        data.reserve((serkey.size() * 8 + 4) / 5);
        ConvertBits<8, 5, true>([&](unsigned char c) { data.push_back(c); }, serkey.begin(), serkey.end());
        std::string ret = bech32::Encode(keyConstants.Bech32HRP(KeyConstants::SAPLING_EXTENDED_SPEND_KEY), data);
        memory_cleanse(serkey.data(), serkey.size());
        memory_cleanse(data.data(), data.size());
        return ret;
    }

    std::string operator()(const libzcash::InvalidEncoding& no) const { return {}; }
};

// Sizes of SaplingPaymentAddress, SaplingExtendedFullViewingKey, and
// SaplingExtendedSpendingKey after ConvertBits<8, 5, true>(). The calculations
// below take the regular serialized size in bytes, convert to bits, and then
// perform ceiling division to get the number of 5-bit clusters.
const size_t ConvertedSaplingPaymentAddressSize = ((32 + 11) * 8 + 4) / 5;
const size_t ConvertedSaplingExtendedFullViewingKeySize = (ZIP32_XFVK_SIZE * 8 + 4) / 5;
const size_t ConvertedSaplingExtendedSpendingKeySize = (ZIP32_XSK_SIZE * 8 + 4) / 5;
const size_t ConvertedSaplingIncomingViewingKeySize = (32 * 8 + 4) / 5;
} // namespace

CTxDestination KeyIO::DecodeDestination(const std::string& str)
{
    std::vector<unsigned char> data;
    uint160 hash;
    if (DecodeBase58Check(str, data)) {
        // base58-encoded Bitcoin addresses.
        // Public-key-hash-addresses have version 0 (or 111 testnet).
        // The data vector contains RIPEMD160(SHA256(pubkey)), where pubkey is the serialized public key.
        const std::vector<unsigned char>& pubkey_prefix = keyConstants.Base58Prefix(KeyConstants::PUBKEY_ADDRESS);
        if (data.size() == hash.size() + pubkey_prefix.size() && std::equal(pubkey_prefix.begin(), pubkey_prefix.end(), data.begin())) {
            std::copy(data.begin() + pubkey_prefix.size(), data.end(), hash.begin());
            return CKeyID(hash);
        }
        // Script-hash-addresses have version 5 (or 196 testnet).
        // The data vector contains RIPEMD160(SHA256(cscript)), where cscript is the serialized redemption script.
        const std::vector<unsigned char>& script_prefix = keyConstants.Base58Prefix(KeyConstants::SCRIPT_ADDRESS);
        if (data.size() == hash.size() + script_prefix.size() && std::equal(script_prefix.begin(), script_prefix.end(), data.begin())) {
            std::copy(data.begin() + script_prefix.size(), data.end(), hash.begin());
            return CScriptID(hash);
        }
        // A plain-YEC post-quantum address (D-Q-20, D-9): a 3-byte version per scheme || keyHash (32 bytes).
        // 35 bytes, so it never collides with the 22-byte P2PKH/P2SH forms above (founders' reward and
        // funding stream strings decode exactly as before); the pre-D-9 form is refused.
        const CChainParams* chain = dynamic_cast<const CChainParams*>(&keyConstants);
        CPQKeyID pq;
        if (chain && DecodePQAddressData(data, PlainPQAddressVersions(chain->NetworkIDString()), pq)) {
            return pq;
        }
        // Falcon multisig ("sqk…"): the same length, a version of its own. Nothing while the node has not built the form.
        uint256 policyHash;
        if (chain && DecodeVersionedHash(data, MultisigVersionIfBuilt(*chain), policyHash)) {
            return CPQMultisigID(pq::SCHEME_FN_DSA_512, policyHash);
        }
    }
    return CNoDestination();
};

CKey KeyIO::DecodeSecret(const std::string& str)
{
    CKey key;
    std::vector<unsigned char> data;
    if (DecodeBase58Check(str, data)) {
        const std::vector<unsigned char>& privkey_prefix = keyConstants.Base58Prefix(KeyConstants::SECRET_KEY);
        if ((data.size() == 32 + privkey_prefix.size() || (data.size() == 33 + privkey_prefix.size() && data.back() == 1)) &&
            std::equal(privkey_prefix.begin(), privkey_prefix.end(), data.begin())) {
            bool compressed = data.size() == 33 + privkey_prefix.size();
            key.Set(data.begin() + privkey_prefix.size(), data.begin() + privkey_prefix.size() + 32, compressed);
        }
    }
    if (!data.empty()) memory_cleanse(data.data(), data.size());
    return key;
}

std::string KeyIO::EncodeSecret(const CKey& key)
{
    assert(key.IsValid());
    std::vector<unsigned char> data = keyConstants.Base58Prefix(KeyConstants::SECRET_KEY);
    data.insert(data.end(), key.begin(), key.end());
    if (key.IsCompressed()) {
        data.push_back(1);
    }
    std::string ret = EncodeBase58Check(data);
    memory_cleanse(data.data(), data.size());
    return ret;
}

CExtPubKey KeyIO::DecodeExtPubKey(const std::string& str)
{
    CExtPubKey key;
    std::vector<unsigned char> data;
    if (DecodeBase58Check(str, data)) {
        const std::vector<unsigned char>& prefix = keyConstants.Base58Prefix(KeyConstants::EXT_PUBLIC_KEY);
        if (data.size() == BIP32_EXTKEY_SIZE + prefix.size() && std::equal(prefix.begin(), prefix.end(), data.begin())) {
            key.Decode(data.data() + prefix.size());
        }
    }
    return key;
}

std::string KeyIO::EncodeExtPubKey(const CExtPubKey& key)
{
    std::vector<unsigned char> data = keyConstants.Base58Prefix(KeyConstants::EXT_PUBLIC_KEY);
    size_t size = data.size();
    data.resize(size + BIP32_EXTKEY_SIZE);
    key.Encode(data.data() + size);
    std::string ret = EncodeBase58Check(data);
    return ret;
}

CExtKey KeyIO::DecodeExtKey(const std::string& str)
{
    CExtKey key;
    std::vector<unsigned char> data;
    if (DecodeBase58Check(str, data)) {
        const std::vector<unsigned char>& prefix = keyConstants.Base58Prefix(KeyConstants::EXT_SECRET_KEY);
        if (data.size() == BIP32_EXTKEY_SIZE + prefix.size() && std::equal(prefix.begin(), prefix.end(), data.begin())) {
            key.Decode(data.data() + prefix.size());
        }
    }
    return key;
}

std::string KeyIO::EncodeExtKey(const CExtKey& key)
{
    std::vector<unsigned char> data = keyConstants.Base58Prefix(KeyConstants::EXT_SECRET_KEY);
    size_t size = data.size();
    data.resize(size + BIP32_EXTKEY_SIZE);
    key.Encode(data.data() + size);
    std::string ret = EncodeBase58Check(data);
    memory_cleanse(data.data(), data.size());
    return ret;
}

std::string KeyIO::EncodeDestination(const CTxDestination& dest)
{
    return std::visit(DestinationEncoder(keyConstants), dest);
}

bool KeyIO::IsValidDestinationString(const std::string& str)
{
    return IsValidDestination(DecodeDestination(str));
}

std::string KeyIO::ZecToYec(const std::string& str)
{
    CTxDestination dest = CNoDestination();
    std::vector<unsigned char> data;
    uint160 hash;
    if (DecodeBase58Check(str, data)) {
        const std::vector<unsigned char>& zec_pubkey_prefix = keyConstants.Base58Prefix(KeyConstants::LEGACY_PUBKEY_ADDRESS);
        if (data.size() == hash.size() + zec_pubkey_prefix.size() && std::equal(zec_pubkey_prefix.begin(), zec_pubkey_prefix.end(), data.begin())) {
            std::copy(data.begin() + zec_pubkey_prefix.size(), data.end(), hash.begin());
            dest = CKeyID(hash);
        } else {
            const std::vector<unsigned char>& zec_script_prefix = keyConstants.Base58Prefix(KeyConstants::LEGACY_SCRIPT_ADDRESS);
            if (data.size() == hash.size() + zec_script_prefix.size() && std::equal(zec_script_prefix.begin(), zec_script_prefix.end(), data.begin())) {
                std::copy(data.begin() + zec_script_prefix.size(), data.end(), hash.begin());
                dest = CScriptID(hash);
            }
        }
    }

    return EncodeDestination(dest);
}

std::string KeyIO::EncodePaymentAddress(const libzcash::PaymentAddress& zaddr)
{
    return std::visit(PaymentAddressEncoder(keyConstants), zaddr);
}

template<typename T1, typename T2, typename T3>
T1 DecodeAny(
    const KeyConstants& keyConstants,
    const std::string& str,
    std::pair<KeyConstants::Base58Type, size_t> sprout,
    std::pair<KeyConstants::Bech32Type, size_t> sapling)
{
    std::vector<unsigned char> data;
    if (DecodeBase58Check(str, data)) {
        const std::vector<unsigned char>& prefix = keyConstants.Base58Prefix(sprout.first);
        if ((data.size() == sprout.second + prefix.size()) &&
            std::equal(prefix.begin(), prefix.end(), data.begin())) {
            CSerializeData serialized(data.begin() + prefix.size(), data.end());
            CDataStream ss(serialized, SER_NETWORK, PROTOCOL_VERSION);
            T2 ret;
            ss >> ret;
            memory_cleanse(serialized.data(), serialized.size());
            memory_cleanse(data.data(), data.size());
            return ret;
        }
    }

    data.clear();
    auto bech = bech32::Decode(str);
    if (bech.first == keyConstants.Bech32HRP(sapling.first) &&
        bech.second.size() == sapling.second) {
        // Bech32 decoding
        data.reserve((bech.second.size() * 5) / 8);
        if (ConvertBits<5, 8, false>([&](unsigned char c) { data.push_back(c); }, bech.second.begin(), bech.second.end())) {
            CDataStream ss(data, SER_NETWORK, PROTOCOL_VERSION);
            T3 ret;
            ss >> ret;
            memory_cleanse(data.data(), data.size());
            return ret;
        }
    }

    if (!data.empty()) memory_cleanse(data.data(), data.size());
    return libzcash::InvalidEncoding();
}

libzcash::PaymentAddress KeyIO::DecodePaymentAddress(const std::string& str)
{
    return DecodeAny<libzcash::PaymentAddress,
        libzcash::SproutPaymentAddress,
        libzcash::SaplingPaymentAddress>(
            keyConstants,
            str,
            std::make_pair(KeyConstants::ZCPAYMENT_ADDRESS, libzcash::SerializedSproutPaymentAddressSize),
            std::make_pair(KeyConstants::SAPLING_PAYMENT_ADDRESS, ConvertedSaplingPaymentAddressSize)
        );
}

bool KeyIO::IsValidPaymentAddressString(const std::string& str) {
    return IsValidPaymentAddress(DecodePaymentAddress(str));
}

std::string KeyIO::ZecToYecShielded(const std::string& str)
{
    libzcash::PaymentAddress zaddr = DecodeAny<libzcash::PaymentAddress,
        libzcash::SproutPaymentAddress,
        libzcash::SaplingPaymentAddress>(
            keyConstants,
            str,
            std::make_pair(KeyConstants::LEGACY_ZCPAYMENT_ADDRESS, libzcash::SerializedSproutPaymentAddressSize),
            std::make_pair(KeyConstants::LEGACY_SAPLING_PAYMENT_ADDRESS, ConvertedSaplingPaymentAddressSize)
        );

    return EncodePaymentAddress(zaddr);
}

std::string KeyIO::EncodeViewingKey(const libzcash::ViewingKey& vk)
{
    return std::visit(ViewingKeyEncoder(keyConstants), vk);
}

std::string KeyIO::EncodeIVK(const libzcash::SaplingIncomingViewingKey& ivk)
{
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << ivk;
    // ConvertBits requires unsigned char, but CDataStream uses char
    std::vector<unsigned char> serkey(ss.begin(), ss.end());
    std::vector<unsigned char> data;
    // See calculation comment below
    data.reserve((serkey.size() * 8 + 4) / 5);
    ConvertBits<8, 5, true>([&](unsigned char c) { data.push_back(c); }, serkey.begin(), serkey.end());
    std::string ret = bech32::Encode(keyConstants.Bech32HRP(KeyConstants::SAPLING_INCOMING_VIEWING_KEY), data);
    memory_cleanse(serkey.data(), serkey.size());
    memory_cleanse(data.data(), data.size());
    return ret;
}

libzcash::SaplingIncomingViewingKey KeyIO::DecodeIVK(const std::string& str)
{
    std::vector<unsigned char> data;
    auto bech = bech32::Decode(str);
    if (bech.first == keyConstants.Bech32HRP(KeyConstants::SAPLING_INCOMING_VIEWING_KEY) &&
        bech.second.size() == ConvertedSaplingIncomingViewingKeySize) {
        // Bech32 decoding
        data.reserve((bech.second.size() * 5) / 8);
        if (ConvertBits<5, 8, false>([&](unsigned char c) { data.push_back(c); }, bech.second.begin(), bech.second.end())) {
            CDataStream ss(data, SER_NETWORK, PROTOCOL_VERSION);
            libzcash::SaplingIncomingViewingKey ret;
            ss >> ret;
            memory_cleanse(data.data(), data.size());
            return ret;
        }
    }

    if (!data.empty()) memory_cleanse(data.data(), data.size());
    libzcash::SaplingIncomingViewingKey ret;
    ret.SetNull();
    return ret;
}

libzcash::ViewingKey KeyIO::DecodeViewingKey(const std::string& str)
{
    return DecodeAny<libzcash::ViewingKey,
        libzcash::SproutViewingKey,
        libzcash::SaplingExtendedFullViewingKey>(
            keyConstants,
            str,
            std::make_pair(KeyConstants::ZCVIEWING_KEY, libzcash::SerializedSproutViewingKeySize),
            std::make_pair(KeyConstants::SAPLING_EXTENDED_FVK, ConvertedSaplingExtendedFullViewingKeySize)
        );
}

std::string KeyIO::EncodeSpendingKey(const libzcash::SpendingKey& zkey)
{
    return std::visit(SpendingKeyEncoder(keyConstants), zkey);
}

libzcash::SpendingKey KeyIO::DecodeSpendingKey(const std::string& str)
{

    return DecodeAny<libzcash::SpendingKey,
        libzcash::SproutSpendingKey,
        libzcash::SaplingExtendedSpendingKey>(
            keyConstants,
            str,
            std::make_pair(KeyConstants::ZCSPENDING_KEY, libzcash::SerializedSproutSpendingKeySize),
            std::make_pair(KeyConstants::SAPLING_EXTENDED_SPEND_KEY, ConvertedSaplingExtendedSpendingKeySize)
        );
}
