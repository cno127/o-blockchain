// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <rest/o_mobile_api_request.h>

#include <univalue.h>

#include <cmath>
#include <exception>
#include <initializer_list>
#include <string>

namespace OMobileApi {

namespace {

bool Fail(ApiError& err, const std::string& code, const std::string& message)
{
    err.http_status = 400;
    err.code = code;
    err.message = message;
    return false;
}

bool RequireFields(const UniValue& json, std::initializer_list<const char*> names, ApiError& err)
{
    for (const char* name : names) {
        if (!json.exists(name)) {
            return Fail(err, "MISSING_PARAMETERS", "Missing required parameters");
        }
    }
    return true;
}

bool ReadString(const UniValue& json, const char* name, std::string& out, ApiError& err)
{
    const UniValue& value = json[name];
    if (!value.isStr()) {
        return Fail(err, "INVALID_PARAMETER_TYPE", std::string("Parameter '") + name + "' must be a string");
    }
    out = value.get_str();
    return true;
}

bool ReadNumber(const UniValue& json, const char* name, double& out, ApiError& err)
{
    const UniValue& value = json[name];
    if (!value.isNum()) {
        return Fail(err, "INVALID_PARAMETER_TYPE", std::string("Parameter '") + name + "' must be a number");
    }
    double parsed{0.0};
    try {
        parsed = value.get_real(); // throws on a number that does not fit a double
    } catch (const std::exception&) {
        return Fail(err, "INVALID_PARAMETER_VALUE", std::string("Parameter '") + name + "' is out of range");
    }
    if (!std::isfinite(parsed)) {
        return Fail(err, "INVALID_PARAMETER_VALUE", std::string("Parameter '") + name + "' is out of range");
    }
    out = parsed;
    return true;
}

} // namespace

UniValue ErrorToJSON(const ApiError& err)
{
    UniValue error(UniValue::VOBJ);
    error.pushKV("success", false);
    error.pushKV("error", err.code);
    error.pushKV("message", err.message);
    return error;
}

bool ParseJSONObjectBody(const std::string& body, UniValue& json, ApiError& err)
{
    if (body.empty()) {
        return Fail(err, "INVALID_JSON", "Invalid JSON in request body");
    }
    bool parsed{false};
    try {
        parsed = json.read(body);
    } catch (const std::exception&) {
        parsed = false;
    }
    if (!parsed) {
        return Fail(err, "INVALID_JSON", "Invalid JSON in request body");
    }
    if (!json.isObject()) {
        return Fail(err, "INVALID_JSON", "Request body must be a JSON object");
    }
    return true;
}

bool ParseRegisterRequest(const std::string& body, RegisterRequest& out, ApiError& err)
{
    try {
        UniValue json;
        if (!ParseJSONObjectBody(body, json, err)) return false;
        if (!RequireFields(json, {"publickey", "government_id", "birth_currency", "country_code", "identity_proof"}, err)) return false;
        return ReadString(json, "publickey", out.publickey, err) &&
               ReadString(json, "government_id", out.government_id, err) &&
               ReadString(json, "birth_currency", out.birth_currency, err) &&
               ReadString(json, "country_code", out.country_code, err) &&
               ReadString(json, "identity_proof", out.identity_proof, err);
    } catch (const std::exception&) {
        return Fail(err, "INVALID_REQUEST", "Request body could not be read");
    }
}

bool ParseSubmitWaterRequest(const std::string& body, SubmitWaterRequest& out, ApiError& err)
{
    try {
        UniValue json;
        if (!ParseJSONObjectBody(body, json, err)) return false;
        if (!RequireFields(json, {"invite_id", "currency", "price", "source_type", "publickey"}, err)) return false;
        if (!ReadString(json, "invite_id", out.invite_id, err) ||
            !ReadString(json, "currency", out.currency, err) ||
            !ReadNumber(json, "price", out.price, err) ||
            !ReadString(json, "source_type", out.source_type, err) ||
            !ReadString(json, "publickey", out.publickey, err)) {
            return false;
        }

        if (out.source_type == "user_online" || out.source_type == "bot_online") {
            if (!json.exists("source_url")) {
                return Fail(err, "MISSING_PARAMETERS", "source_url required for online measurements");
            }
            out.proof_type = "url";
            if (!ReadString(json, "source_url", out.proof_data, err)) return false;
        } else {
            if (!json.exists("location")) {
                return Fail(err, "MISSING_PARAMETERS", "location required for offline measurements");
            }
            out.proof_type = "gps_photo";
            if (!ReadString(json, "location", out.proof_data, err)) return false;
            if (json.exists("image_hash")) {
                std::string image_hash;
                if (!ReadString(json, "image_hash", image_hash, err)) return false;
                out.proof_data += ":" + image_hash;
            }
        }
        return true;
    } catch (const std::exception&) {
        return Fail(err, "INVALID_REQUEST", "Request body could not be read");
    }
}

bool ParseSubmitExchangeRequest(const std::string& body, SubmitExchangeRequest& out, ApiError& err)
{
    try {
        UniValue json;
        if (!ParseJSONObjectBody(body, json, err)) return false;
        if (!RequireFields(json, {"invite_id", "from_currency", "to_currency", "exchange_rate", "publickey"}, err)) return false;
        if (!ReadString(json, "invite_id", out.invite_id, err) ||
            !ReadString(json, "from_currency", out.from_currency, err) ||
            !ReadString(json, "to_currency", out.to_currency, err) ||
            !ReadNumber(json, "exchange_rate", out.exchange_rate, err) ||
            !ReadString(json, "publickey", out.publickey, err)) {
            return false;
        }
        out.proof_data.clear();
        if (json.exists("source_url")) {
            if (!ReadString(json, "source_url", out.proof_data, err)) return false;
        }
        return true;
    } catch (const std::exception&) {
        return Fail(err, "INVALID_REQUEST", "Request body could not be read");
    }
}

ApiError SubmitNotImplemented()
{
    ApiError err;
    err.http_status = HTTP_STATUS_NOT_IMPLEMENTED;
    err.code = "NOT_IMPLEMENTED";
    err.message = "Measurement submission through this API is not implemented: no transaction was created, nothing was recorded and no reward is due.";
    return err;
}

} // namespace OMobileApi
