// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

/**
 * RPC commands for creating and broadcasting O Blockchain transactions
 * 
 * These commands create actual blockchain transactions (with OP_RETURN)
 * containing O-specific data that will be validated and stored by all nodes.
 */

#include <rpc/server.h>
#include <rpc/server_util.h>
#include <rpc/util.h>
#include <consensus/validation.h>
#include <core_io.h>
#include <interfaces/wallet.h>
#include <key_io.h>
#include <node/context.h>
#include <policy/policy.h>
#include <primitives/o_sign.h>
#include <primitives/o_transactions.h>
#include <primitives/transaction.h>
#include <rpc/blockchain.h>
#include <rpc/request.h>
#include <script/signingprovider.h>
#include <univalue.h>
#include <util/moneystr.h>
#include <util/strencodings.h>
#include <util/string.h>
#include <validation.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/spend.h>
#include <wallet/wallet.h>
#include <wallet/rpc/wallet.h>
#include <wallet/rpc/util.h>

#include <optional>

using namespace OTransactions;
using wallet::CWallet;
using wallet::GetWalletForJSONRPCRequest;

// The O transaction commands are registered with the node's commands, so their request carries
// the node context (wallet commands are registered through the wallet loader, which hands them
// the wallet context). Take the wallet context from the node's wallet loader, then pick the
// wallet the usual way: the one named in /wallet/<name>, or the only wallet loaded.
static std::shared_ptr<CWallet> GetWalletForORequest(const JSONRPCRequest& request)
{
    node::NodeContext& node = EnsureAnyNodeContext(request.context);
    if (!node.wallet_loader) {
        throw JSONRPCError(RPC_WALLET_NOT_FOUND, "This node runs without wallet support");
    }
    JSONRPCRequest wallet_request = request;
    wallet_request.context = node.wallet_loader->context();
    return GetWalletForJSONRPCRequest(wallet_request);
}

// Helper function to create and broadcast O transaction
static UniValue CreateAndBroadcastOTransaction(
    const CScript& opReturnScript,
    const std::string& txType,
    CWallet* pwallet)
{
    // Create transaction
    CMutableTransaction mtx;
    mtx.version = CTransaction::CURRENT_VERSION;
    
    // Add OP_RETURN output (no value, just data)
    CTxOut opReturnOut;
    opReturnOut.nValue = 0;
    opReturnOut.scriptPubKey = opReturnScript;
    mtx.vout.push_back(opReturnOut);
    
    // Add change output (wallet will fill this in CreateTransaction)
    
    // Create funding transaction using wallet
    if (!pwallet) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Wallet not found");
    }
    
    // TODO: Implement full wallet integration
    // For now, return transaction hex for manual broadcast
    
    CTransaction tx(mtx);
    
    UniValue result(UniValue::VOBJ);
    result.pushKV("txid", tx.GetHash().GetHex());
    result.pushKV("tx_hex", EncodeHexTx(tx));
    result.pushKV("type", txType);
    result.pushKV("status", "created");
    result.pushKV("note", "Transaction created. Use sendrawtransaction to broadcast.");
    
    return result;
}

// Private key of one of this wallet's keys, to sign an O message with.
// GetSolvingProvider() never holds private keys in a descriptor wallet, so the commands below could
// not sign. The key of an address is derived by the descriptor key manager that owns it: its signing
// provider for that public key includes the private key when the wallet has it (the same source
// signmessage uses). The caller holds cs_wallet and has checked that the wallet is unlocked.
static CKey GetWalletKeyForOSigning(const CWallet& wallet, const CPubKey& pubkey)
{
    for (wallet::ScriptPubKeyMan* spkm : wallet.GetAllScriptPubKeyMans()) {
        const auto* desc_spkm = dynamic_cast<const wallet::DescriptorScriptPubKeyMan*>(spkm);
        if (!desc_spkm) continue;
        const std::unique_ptr<FlatSigningProvider> keys = desc_spkm->GetSigningProvider(pubkey);
        CKey key;
        if (keys && keys->GetKey(pubkey.GetID(), key) && key.IsValid() && key.GetPubKey() == pubkey) {
            return key;
        }
    }
    throw JSONRPCError(RPC_WALLET_ERROR,
        "This wallet does not hold the private key of the public key to sign with "
        "(a wallet without private keys, or a key of another wallet)");
}

/** A public key given to a command, which must be a key of this wallet (it signs with it). */
static CPubKey ParseOSigningPubKey(const UniValue& value)
{
    const std::vector<unsigned char> bytes = ParseHex(value.get_str());
    const CPubKey pubkey(bytes.begin(), bytes.end());
    if (bytes.size() != CPubKey::COMPRESSED_SIZE || !pubkey.IsValid()) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid public key (expected a 33-byte compressed key, hex)");
    }
    return pubkey;
}

// ===== RPC Command Implementations =====

static RPCHelpMan submituserverificationtx()
{
    return RPCHelpMan{
        "submituserverificationtx",
        "Create a USER_VERIFY blockchain transaction.\n"
        "This transaction will be validated and stored by all nodes.\n",
        {
            {"user_id", RPCArg::Type::STR, RPCArg::Optional::NO, "Unique user ID from identity provider"},
            {"identity_provider", RPCArg::Type::STR, RPCArg::Optional::NO, "Provider: 'brightid', 'kyc_usa', 'worldcoin', etc."},
            {"country_code", RPCArg::Type::STR, RPCArg::Optional::NO, "ISO 3166-1 alpha-3 country code (USA, FRA, MEX)"},
            {"birth_currency", RPCArg::Type::STR, RPCArg::Optional::NO, "Birth currency for UBI (OUSD, OEUR, OMXN) - IMMUTABLE!"},
            {"verification_data", RPCArg::Type::STR, RPCArg::Optional::NO, "JSON verification data from provider"},
            {"provider_signature", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Provider's signature (hex)"},
            {"expiration", RPCArg::Type::NUM, RPCArg::Default{0}, "Expiration timestamp (0 = never)"},
            {"o_pubkey", RPCArg::Type::STR, RPCArg::Optional::OMITTED, "Public key to register, hex; it must be a key of this wallet, which signs with it (default = a new key of this wallet)"},
            {"timestamp", RPCArg::Type::STR, RPCArg::Optional::OMITTED, "Time of the verification as the provider signed it (Unix time, number or numeric string). The provider's signature covers it, with the public key: both must be the ones the provider was given. Default = now, which no signature made beforehand can match."},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "txid", "Transaction ID"},
                {RPCResult::Type::STR_HEX, "tx_hex", "Transaction hex for broadcasting"},
                {RPCResult::Type::STR, "type", "Transaction type (USER_VERIFY)"},
                {RPCResult::Type::STR, "user_key", "Composite key: provider:userid"},
                {RPCResult::Type::STR, "birth_currency", "Birth currency"},
            }
        },
        RPCExamples{
            HelpExampleCli("submituserverificationtx", "\"0x1a2b...\" \"brightid\" \"USA\" \"OUSD\" '{\"score\":95}' \"0xabcd...\"")
            + HelpExampleRpc("submituserverificationtx", "\"0x1a2b...\", \"brightid\", \"USA\", \"OUSD\", '{\"score\":95}', \"0xabcd...\"")
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            // Get wallet
            std::shared_ptr<CWallet> const pwallet = GetWalletForORequest(request);
            if (!pwallet) throw JSONRPCError(RPC_WALLET_NOT_FOUND, "Wallet not found");
            
            LOCK(pwallet->cs_wallet);
            
            // Ensure wallet is unlocked for signing
            EnsureWalletIsUnlocked(*pwallet);
            
            // Parse parameters
            CUserVerificationData data;
            data.user_id = request.params[0].get_str();
            data.identity_provider = request.params[1].get_str();
            data.country_code = request.params[2].get_str();
            data.birth_currency = request.params[3].get_str();
            data.verification_data = request.params[4].get_str();
            data.provider_sig = ParseHex(request.params[5].get_str());
            data.timestamp = GetTime();
            if (request.params.size() > 8 && !request.params[8].isNull()) {
                data.timestamp = request.params[8].isNum() ? request.params[8].getInt<int64_t>()
                                                           : LocaleIndependentAtoi<int64_t>(request.params[8].get_str());
                if (data.timestamp <= 0) throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid timestamp");
            }
            data.expiration = (request.params.size() > 6 && !request.params[6].isNull()) ? request.params[6].getInt<int64_t>() : 0;
            
            // Get O pubkey from wallet
            CPubKey o_pubkey;
            
            if (request.params.size() > 7 && !request.params[7].isNull()) {
                // Parse provided pubkey if given
                std::vector<unsigned char> pubkey_bytes = ParseHex(request.params[7].get_str());
                if (pubkey_bytes.size() != 33 && pubkey_bytes.size() != 65) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid pubkey format (expected 33 or 65 bytes)");
                }
                o_pubkey = CPubKey(pubkey_bytes.begin(), pubkey_bytes.end());
                if (!o_pubkey.IsValid()) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid pubkey");
                }
                // The wallet must hold this key: it signs below
            } else {
                // Get pubkey from wallet
                util::Result<CTxDestination> dest_result = pwallet->GetNewDestination(OutputType::LEGACY, "user_verification");
                if (!dest_result) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to get wallet address: " + util::ErrorString(dest_result).original);
                }
                
                CTxDestination dest = *dest_result;
                
                const PKHash* pkhash = std::get_if<PKHash>(&dest);
                if (!pkhash) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Address is not a valid public key hash");
                }
                
                CKeyID keyid = ToKeyID(*pkhash);
                
                // Get public key from wallet
                CScript script_pubkey = GetScriptForDestination(dest);
                std::unique_ptr<SigningProvider> provider = pwallet->GetSolvingProvider(script_pubkey);
                if (!provider || !provider->GetPubKey(keyid, o_pubkey)) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to get public key from wallet");
                }
            }
            
            data.o_pubkey = o_pubkey;
            
            // Sign with the private key of o_pubkey. The node refuses a user verification that
            // does not carry the user's signature, so a key this wallet cannot sign with is an error.
            {
                const CKey private_key = GetWalletKeyForOSigning(*pwallet, o_pubkey);
                std::vector<unsigned char> signature_vec;
                if (!OTransactions::SignOMessageHash(private_key, data.GetHash(), signature_vec)) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to sign user verification");
                }
                data.user_sig = signature_vec;
            }
            
            // Validate data
            if (!data.IsValid()) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid user verification data");
            }
            
            // Create OP_RETURN script
            CScript opReturnScript = data.ToScript();
            
            // Create and broadcast transaction
            UniValue result = CreateAndBroadcastOTransaction(opReturnScript, "USER_VERIFY", pwallet.get());
            
            // Add extra info
            std::string user_key = data.identity_provider + ":" + data.user_id;
            result.pushKV("user_key", user_key);
            result.pushKV("birth_currency", data.birth_currency);
            result.pushKV("country", data.country_code);
            
            return result;
        },
    };
}

static RPCHelpMan submitwaterpricetx()
{
    return RPCHelpMan{
        "submitwaterpricetx",
        "Create a WATER_PRICE blockchain transaction.\n"
        "This transaction will be validated and stored by all nodes.\n",
        {
            {"currency_code", RPCArg::Type::STR, RPCArg::Optional::NO, "Currency code (USD, EUR, JPY, etc.)"},
            {"price", RPCArg::Type::STR, RPCArg::Optional::NO, "Price paid for the container * 1,000,000 (6 decimal places, numeric string or number)"},
            {"invite_id", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Measurement invitation ID"},
            {"proof_type", RPCArg::Type::STR, RPCArg::Optional::NO, "'url' or 'gps_photo'"},
            {"proof_data", RPCArg::Type::STR, RPCArg::Optional::NO, "URL or GPS coords + photo hash"},
            {"measurer_pubkey", RPCArg::Type::STR, RPCArg::Optional::OMITTED, "Public key that signs, hex: the key this wallet's user is verified with and was invited on. Default = a new key of this wallet, which is no verified user's key: the measurement is then refused."},
            {"container_quantity", RPCArg::Type::STR, RPCArg::Default{"1"}, "Size of the container the price was paid for, in container_unit, at most three decimals (33.8). One container of about a liter: 0.9 L to 1.1 L."},
            {"container_unit", RPCArg::Type::STR, RPCArg::Default{"L"}, "L, mL, US fl oz, UK fl oz, US pint, UK pint, US quart, UK quart, US gal or UK gal. The US and the UK ounce, pint, quart and gallon are different sizes: name the system."},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "txid", "Transaction ID"},
                {RPCResult::Type::STR_HEX, "tx_hex", "Transaction hex for broadcasting"},
                {RPCResult::Type::STR, "type", "Transaction type (WATER_PRICE)"},
                {RPCResult::Type::STR, "currency", "Currency measured"},
                {RPCResult::Type::NUM, "price", "Price paid for the container, in fiat units"},
                {RPCResult::Type::STR, "container", "The container, as read (for instance \"33.800 US fl oz\")"},
                {RPCResult::Type::NUM, "container_liters", "The container in liters (kept to six decimals, rounded down)"},
                {RPCResult::Type::NUM, "price_per_liter", "Price of one liter, in fiat units (kept to six decimals, rounded down): what the averages use"},
                {RPCResult::Type::STR, "proof_type", "Proof type"},
                {RPCResult::Type::STR_HEX, "measurer", "Public key that signed"},
                {RPCResult::Type::STR_HEX, "measurement_id", "Id of this measurement, the one a validation names"},
            }
        },
        RPCExamples{
            HelpExampleCli("submitwaterpricetx", "\"USD\" 1500000 \"abc123...\" \"url\" \"https://walmart.com/water\"")
            + HelpExampleCli("submitwaterpricetx", "\"USD\" 1690000 \"abc123...\" \"url\" \"https://walmart.com/water\" \"02ab...\" 33.8 \"US fl oz\"")
            + HelpExampleRpc("submitwaterpricetx", "\"USD\", 1500000, \"abc123...\", \"url\", \"https://walmart.com/water\"")
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            // Get wallet
            std::shared_ptr<CWallet> const pwallet = GetWalletForORequest(request);
            if (!pwallet) throw JSONRPCError(RPC_WALLET_NOT_FOUND, "Wallet not found");
            
            LOCK(pwallet->cs_wallet);
            
            // Ensure wallet is unlocked for signing
            EnsureWalletIsUnlocked(*pwallet);
            
            // Parse parameters
            CWaterPriceMeasurementData data;
            data.currency_code = request.params[0].get_str();
            // Handle price as either number or string (bitcoin-cli sometimes passes as string)
            if (request.params[1].isNum()) {
                data.price = request.params[1].getInt<int64_t>();
            } else {
                std::string price_str = request.params[1].get_str();
                data.price = LocaleIndependentAtoi<int64_t>(price_str);
            }
            data.invite_id = ParseHashV(request.params[2], "invite_id");
            data.proof_type = request.params[3].get_str();
            data.proof_data = request.params[4].get_str();
            data.timestamp = GetTime();

            // The container the price was paid for. Not given: one liter.
            if (request.params.size() > 6 && !request.params[6].isNull()) {
                if (!ParseFixedPoint(request.params[6].getValStr(), 3, &data.container_quantity)) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "container_quantity must be a number with at most three decimals, for instance 33.8");
                }
            }
            if (request.params.size() > 7 && !request.params[7].isNull()) {
                const auto unit{ParseContainerUnit(request.params[7].get_str())};
                if (!unit) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "container_unit must be one of: L, mL, US fl oz, UK fl oz, US pint, UK pint, US quart, UK quart, US gal, UK gal. "
                                                              "A fluid ounce, pint, quart or gallon needs its system: the US and the UK ones are not the same size.");
                }
                data.container_unit = *unit;
            }
            if (!IsContainerAccepted(data.container_quantity, data.container_unit)) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("The container measured is one container of %d mL to %d mL (about a liter); this one is not.",
                                                                    CONTAINER_MIN_MILLILITERS, CONTAINER_MAX_MILLILITERS));
            }
            
            // The key that signs. It must be the key the measurer is verified with: a
            // measurement or a validation is refused unless its signer is a verified user.
            CPubKey measurer_pubkey;
            if (request.params.size() > 5 && !request.params[5].isNull()) {
                measurer_pubkey = ParseOSigningPubKey(request.params[5]); // the wallet must hold it: it signs below
            } else {
                // No key given: a new key of this wallet, which no user is verified with.
                util::Result<CTxDestination> dest_result = pwallet->GetNewDestination(OutputType::LEGACY, "measurement");
                if (!dest_result) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to get wallet address: " + util::ErrorString(dest_result).original);
                }
            
                CTxDestination dest = *dest_result;
                const PKHash* pkhash = std::get_if<PKHash>(&dest);
                if (!pkhash) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Address is not a valid public key hash");
                }
            
                CKeyID keyid = ToKeyID(*pkhash);
            
                CScript script_pubkey = GetScriptForDestination(dest);
                std::unique_ptr<SigningProvider> provider = pwallet->GetSolvingProvider(script_pubkey);
                if (!provider || !provider->GetPubKey(keyid, measurer_pubkey)) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to get public key from wallet");
                }
            }
            
            data.measurer = measurer_pubkey;
            
            // Sign the measurement with measurer's private key
            const CKey private_key = GetWalletKeyForOSigning(*pwallet, measurer_pubkey);
            
            uint256 hash = data.GetHash();
            std::vector<unsigned char> signature_vec;
            if (!OTransactions::SignOMessageHash(private_key, hash, signature_vec)) {
                throw JSONRPCError(RPC_WALLET_ERROR, "Failed to sign measurement");
            }
            
            data.signature = signature_vec;
            
            // Validate data
            if (!data.IsValid()) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid water price measurement data");
            }
            
            // Create OP_RETURN script
            CScript opReturnScript = data.ToScript();
            
            // Create and broadcast transaction
            UniValue result = CreateAndBroadcastOTransaction(opReturnScript, "WATER_PRICE", pwallet.get());
            
            // Add extra info
            result.pushKV("currency", data.currency_code);
            result.pushKV("price", data.GetPriceAsDouble());
            result.pushKV("container", strprintf("%d.%03d %s", data.container_quantity / CONTAINER_QUANTITY_UNITS, data.container_quantity % CONTAINER_QUANTITY_UNITS, ContainerUnitName(data.container_unit)));
            result.pushKV("container_liters", static_cast<double>(ContainerMicroliters(data.container_quantity, data.container_unit).value_or(0)) / 1000000.0);
            result.pushKV("price_per_liter", static_cast<double>(data.PricePerLiter().value_or(0)) / 1000000.0);
            result.pushKV("proof_type", data.proof_type);
            result.pushKV("measurer", HexStr(data.measurer.GetPubKey()));
            result.pushKV("measurement_id", data.GetHash().GetHex());
            
            return result;
        },
    };
}

static RPCHelpMan submitexchangeratetx()
{
    return RPCHelpMan{
        "submitexchangeratetx",
        "Create an EXCHANGE_RATE blockchain transaction.\n"
        "This transaction will be validated and stored by all nodes.\n",
        {
            {"from_currency", RPCArg::Type::STR, RPCArg::Optional::NO, "From currency (e.g., OUSD)"},
            {"to_currency", RPCArg::Type::STR, RPCArg::Optional::NO, "To currency (e.g., USD)"},
            {"exchange_rate", RPCArg::Type::STR, RPCArg::Optional::NO, "Rate * 1,000,000 (6 decimal places, numeric string or number)"},
            {"invite_id", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Measurement invitation ID"},
            {"proof_data", RPCArg::Type::STR, RPCArg::Optional::NO, "Exchange platform URL or proof"},
            {"measurer_pubkey", RPCArg::Type::STR, RPCArg::Optional::OMITTED, "Public key that signs, hex: the key this wallet's user is verified with and was invited on. Default = a new key of this wallet, which is no verified user's key: the measurement is then refused."},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "txid", "Transaction ID"},
                {RPCResult::Type::STR_HEX, "tx_hex", "Transaction hex for broadcasting"},
                {RPCResult::Type::STR, "type", "Transaction type (EXCHANGE_RATE)"},
                {RPCResult::Type::STR, "from_currency", "From currency"},
                {RPCResult::Type::STR, "to_currency", "To currency"},
                {RPCResult::Type::NUM, "rate", "Exchange rate"},
                {RPCResult::Type::STR_HEX, "measurer", "Public key that signed"},
                {RPCResult::Type::STR_HEX, "measurement_id", "Id of this measurement, the one a validation names"},
            }
        },
        RPCExamples{
            HelpExampleCli("submitexchangeratetx", "\"OUSD\" \"USD\" 1500000 \"def456...\" \"https://exchange.com/OUSD-USD\"")
            + HelpExampleRpc("submitexchangeratetx", "\"OUSD\", \"USD\", 1500000, \"def456...\", \"https://exchange.com/OUSD-USD\"")
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            // Get wallet
            std::shared_ptr<CWallet> const pwallet = GetWalletForORequest(request);
            if (!pwallet) throw JSONRPCError(RPC_WALLET_NOT_FOUND, "Wallet not found");
            
            LOCK(pwallet->cs_wallet);
            
            // Ensure wallet is unlocked for signing
            EnsureWalletIsUnlocked(*pwallet);
            
            // Parse parameters
            CExchangeRateMeasurementData data;
            data.from_currency = request.params[0].get_str();
            data.to_currency = request.params[1].get_str();
            // Handle exchange_rate as either number or string (bitcoin-cli sometimes passes as string)
            if (request.params[2].isNum()) {
                data.exchange_rate = request.params[2].getInt<int64_t>();
            } else {
                std::string rate_str = request.params[2].get_str();
                data.exchange_rate = LocaleIndependentAtoi<int64_t>(rate_str);
            }
            data.invite_id = ParseHashV(request.params[3], "invite_id");
            data.proof_data = request.params[4].get_str();
            data.timestamp = GetTime();
            
            // The key that signs. It must be the key the measurer is verified with: a
            // measurement or a validation is refused unless its signer is a verified user.
            CPubKey measurer_pubkey;
            if (request.params.size() > 5 && !request.params[5].isNull()) {
                measurer_pubkey = ParseOSigningPubKey(request.params[5]); // the wallet must hold it: it signs below
            } else {
                // No key given: a new key of this wallet, which no user is verified with.
                util::Result<CTxDestination> dest_result = pwallet->GetNewDestination(OutputType::LEGACY, "measurement");
                if (!dest_result) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to get wallet address: " + util::ErrorString(dest_result).original);
                }
            
                CTxDestination dest = *dest_result;
                const PKHash* pkhash = std::get_if<PKHash>(&dest);
                if (!pkhash) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Address is not a valid public key hash");
                }
            
                CKeyID keyid = ToKeyID(*pkhash);
            
                CScript script_pubkey = GetScriptForDestination(dest);
                std::unique_ptr<SigningProvider> provider = pwallet->GetSolvingProvider(script_pubkey);
                if (!provider || !provider->GetPubKey(keyid, measurer_pubkey)) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to get public key from wallet");
                }
            }
            
            data.measurer = measurer_pubkey;
            
            // Sign the measurement with measurer's private key
            const CKey private_key = GetWalletKeyForOSigning(*pwallet, measurer_pubkey);
            
            uint256 hash = data.GetHash();
            std::vector<unsigned char> signature_vec;
            if (!OTransactions::SignOMessageHash(private_key, hash, signature_vec)) {
                throw JSONRPCError(RPC_WALLET_ERROR, "Failed to sign measurement");
            }
            
            data.signature = signature_vec;
            
            // Validate data
            if (!data.IsValid()) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid exchange rate measurement data");
            }
            
            // Create OP_RETURN script
            CScript opReturnScript = data.ToScript();
            
            // Create and broadcast transaction
            UniValue result = CreateAndBroadcastOTransaction(opReturnScript, "EXCHANGE_RATE", pwallet.get());
            
            // Add extra info
            result.pushKV("from_currency", data.from_currency);
            result.pushKV("to_currency", data.to_currency);
            result.pushKV("rate", data.GetRateAsDouble());
            result.pushKV("measurer", HexStr(data.measurer.GetPubKey()));
            result.pushKV("measurement_id", data.GetHash().GetHex());
            
            return result;
        },
    };
}

static RPCHelpMan submitvalidationtx()
{
    return RPCHelpMan{
        "submitvalidationtx",
        "Create a MEASUREMENT_VALIDATION blockchain transaction.\n"
        "This transaction will be validated and stored by all nodes.\n",
        {
            {"measurement_id", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "ID of measurement being validated"},
            {"measurement_type", RPCArg::Type::STR, RPCArg::Optional::NO, "'water_price' or 'exchange_rate'"},
            {"validation_result", RPCArg::Type::BOOL, RPCArg::Default{true}, "true = valid, false = invalid"},
            {"validation_notes", RPCArg::Type::STR, RPCArg::Default{""}, "Optional notes (e.g., why invalid)"},
            {"validator_pubkey", RPCArg::Type::STR, RPCArg::Optional::OMITTED, "Public key that signs, hex: the key this wallet's user is verified with. Default = a new key of this wallet, which is no verified user's key: the validation is then refused."},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "txid", "Transaction ID"},
                {RPCResult::Type::STR_HEX, "tx_hex", "Transaction hex for broadcasting"},
                {RPCResult::Type::STR, "type", "Transaction type (MEASUREMENT_VALIDATION)"},
                {RPCResult::Type::STR_HEX, "measurement_id", "Measurement being validated"},
                {RPCResult::Type::BOOL, "result", "Validation result"},
            }
        },
        RPCExamples{
            HelpExampleCli("submitvalidationtx", "\"abc123...\" \"water_price\" true \"Verified URL accessible\"")
            + HelpExampleRpc("submitvalidationtx", "\"abc123...\", \"water_price\", true, \"Verified URL accessible\"")
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            // Get wallet
            std::shared_ptr<CWallet> const pwallet = GetWalletForORequest(request);
            if (!pwallet) throw JSONRPCError(RPC_WALLET_NOT_FOUND, "Wallet not found");
            
            LOCK(pwallet->cs_wallet);
            
            // Ensure wallet is unlocked for signing
            EnsureWalletIsUnlocked(*pwallet);
            
            // Parse parameters
            CMeasurementValidationData data;
            data.measurement_id = ParseHashV(request.params[0], "measurement_id");
            
            std::string type_str = request.params[1].get_str();
            if (type_str == "water_price") {
                data.measurement_type = OTxType::WATER_PRICE;
            } else if (type_str == "exchange_rate") {
                data.measurement_type = OTxType::EXCHANGE_RATE;
            } else {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "measurement_type must be 'water_price' or 'exchange_rate'");
            }
            
            data.validation_result = request.params[2].isNull() ? true : request.params[2].get_bool();
            data.validation_notes = request.params[3].isNull() ? "" : request.params[3].get_str();
            data.timestamp = GetTime();
            
            // The key that signs. It must be the key the validator is verified with: a
            // measurement or a validation is refused unless its signer is a verified user.
            CPubKey validator_pubkey;
            if (request.params.size() > 4 && !request.params[4].isNull()) {
                validator_pubkey = ParseOSigningPubKey(request.params[4]); // the wallet must hold it: it signs below
            } else {
                // No key given: a new key of this wallet, which no user is verified with.
                util::Result<CTxDestination> dest_result = pwallet->GetNewDestination(OutputType::LEGACY, "validation");
                if (!dest_result) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to get wallet address: " + util::ErrorString(dest_result).original);
                }
            
                CTxDestination dest = *dest_result;
                const PKHash* pkhash = std::get_if<PKHash>(&dest);
                if (!pkhash) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Address is not a valid public key hash");
                }
            
                CKeyID keyid = ToKeyID(*pkhash);
            
                CScript script_pubkey = GetScriptForDestination(dest);
                std::unique_ptr<SigningProvider> provider = pwallet->GetSolvingProvider(script_pubkey);
                if (!provider || !provider->GetPubKey(keyid, validator_pubkey)) {
                    throw JSONRPCError(RPC_WALLET_ERROR, "Failed to get public key from wallet");
                }
            }
            
            data.validator = validator_pubkey;
            
            // Sign the validation with validator's private key
            const CKey private_key = GetWalletKeyForOSigning(*pwallet, validator_pubkey);
            
            uint256 hash = data.GetHash();
            std::vector<unsigned char> signature_vec;
            if (!OTransactions::SignOMessageHash(private_key, hash, signature_vec)) {
                throw JSONRPCError(RPC_WALLET_ERROR, "Failed to sign validation");
            }
            
            data.signature = signature_vec;
            
            // Validate data
            if (!data.IsValid()) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid validation data");
            }
            
            // Create OP_RETURN script
            CScript opReturnScript = data.ToScript();
            
            // Create and broadcast transaction
            UniValue result = CreateAndBroadcastOTransaction(opReturnScript, "MEASUREMENT_VALIDATION", pwallet.get());
            
            // Add extra info
            result.pushKV("measurement_id", data.measurement_id.GetHex());
            result.pushKV("result", data.validation_result);
            result.pushKV("measurement_type", type_str);
            result.pushKV("validator", HexStr(data.validator.GetPubKey()));
            
            return result;
        },
    };
}

static RPCHelpMan submitinvitetx()
{
    return RPCHelpMan{
        "submitinvitetx",
        "Create a MEASUREMENT_INVITE blockchain transaction.\n"
        "NOT ACCEPTED BY THE CHAIN since December 2026: nobody invites, every block carries the\n"
        "invitations it draws in its reward transaction (read them with 'getblock <hash> 2').\n"
        "The transaction this command builds can be mined; the invitation in it is not stored.\n"
        "Kept so that the refusal can be tested.\n",
        {
            {"invite_id", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Unique invitation ID"},
            {"invited_user_pubkey", RPCArg::Type::STR, RPCArg::Optional::NO, "Public key of invited user"},
            {"measurement_type", RPCArg::Type::STR, RPCArg::Optional::NO, "'water_price' or 'exchange_rate'"},
            {"currency_code", RPCArg::Type::STR, RPCArg::Default{""}, "Optional: specific currency"},
            {"expires_at", RPCArg::Type::STR, RPCArg::Optional::NO, "Expiration timestamp (numeric string or number)"},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "txid", "Transaction ID"},
                {RPCResult::Type::STR_HEX, "tx_hex", "Transaction hex for broadcasting"},
                {RPCResult::Type::STR, "type", "Transaction type (MEASUREMENT_INVITE)"},
                {RPCResult::Type::STR_HEX, "invite_id", "Invitation ID"},
                {RPCResult::Type::STR, "invited_user", "Invited user pubkey"},
            }
        },
        RPCExamples{
            HelpExampleCli("submitinvitetx", "\"abc123...\" \"02def456...\" \"water_price\" \"USD\" 1730604800")
            + HelpExampleRpc("submitinvitetx", "\"abc123...\", \"02def456...\", \"water_price\", \"USD\", 1730604800")
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            // Get wallet
            std::shared_ptr<CWallet> const pwallet = GetWalletForORequest(request);
            if (!pwallet) throw JSONRPCError(RPC_WALLET_NOT_FOUND, "Wallet not found");
            
            // Parse parameters
            CMeasurementInviteData data;
            data.invite_id = ParseHashV(request.params[0], "invite_id");
            
            // Parse invited user pubkey
            std::vector<unsigned char> pubkey_bytes = ParseHex(request.params[1].get_str());
            data.invited_user = CPubKey(pubkey_bytes.begin(), pubkey_bytes.end());
            
            std::string type_str = request.params[2].get_str();
            if (type_str == "water_price") {
                data.measurement_type = 0x02;
            } else if (type_str == "exchange_rate") {
                data.measurement_type = 0x03;
            } else {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "measurement_type must be 'water_price' or 'exchange_rate'");
            }
            
            data.currency_code = request.params[3].isNull() ? "" : request.params[3].get_str();
            // Handle expires_at as either number or string (bitcoin-cli sometimes passes as string)
            if (request.params[4].isNum()) {
                data.expires_at = request.params[4].getInt<int64_t>();
            } else {
                std::string expires_str = request.params[4].get_str();
                data.expires_at = LocaleIndependentAtoi<int64_t>(expires_str);
            }
            data.created_at = GetTime();
            data.block_height = 0; // Will be set when included in block
            
            // TODO: Sign with system/miner key
            data.signature = {};
            
            // Validate data
            if (!data.IsValid()) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid invitation data");
            }
            
            // Create OP_RETURN script
            CScript opReturnScript = data.ToScript();
            
            // Create and broadcast transaction
            UniValue result = CreateAndBroadcastOTransaction(opReturnScript, "MEASUREMENT_INVITE", pwallet.get());
            
            // Add extra info
            result.pushKV("invite_id", data.invite_id.GetHex());
            result.pushKV("invited_user", HexStr(data.invited_user.GetPubKey()));
            result.pushKV("measurement_type", type_str);
            result.pushKV("currency", data.currency_code);
            
            return result;
        },
    };
}

// ===== RPC Command Registration =====

void RegisterOBlockchainTxRPCCommands(CRPCTable& t)
{
    static const CRPCCommand commands[] = {
        // O Blockchain Transaction Creation
        {"blockchain", &submituserverificationtx},
        {"blockchain", &submitwaterpricetx},
        {"blockchain", &submitexchangeratetx},
        {"blockchain", &submitvalidationtx},
        {"blockchain", &submitinvitetx},
    };
    
    for (const auto& c : commands) {
        t.appendCommand(c.name, &c);
    }
}

