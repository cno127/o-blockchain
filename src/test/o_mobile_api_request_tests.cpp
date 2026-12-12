// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Request-body parsing of the mobile REST API (issue #20): a malformed body
// must be answered with an HTTP 400 and must never throw, because nothing
// catches an exception that leaves a REST handler (the node would stop).

#include <rest/o_mobile_api_request.h>

#include <univalue.h>

#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

using namespace OMobileApi;

namespace {

const std::string REGISTER_OK{R"({"publickey":"02aa","government_id":"X1","birth_currency":"OUSD","country_code":"US","identity_proof":"p"})"};
const std::string WATER_ONLINE_OK{R"({"invite_id":"ab","currency":"USD","price":1.25,"source_type":"user_online","publickey":"02aa","source_url":"https://example.org/w"})"};
const std::string WATER_OFFLINE_OK{R"({"invite_id":"ab","currency":"USD","price":2,"source_type":"user_offline","publickey":"02aa","location":"48.1,2.3","image_hash":"ff"})"};
const std::string EXCHANGE_OK{R"({"invite_id":"ab","from_currency":"OUSD","to_currency":"USD","exchange_rate":1.5,"publickey":"02aa"})"};

//! Bodies that are not a JSON object at all.
const std::vector<std::string> NOT_AN_OBJECT{
    "",
    "not json",
    "{",
    R"({"publickey":)",
    "[]",
    "[1,2,3]",
    "\"a string\"",
    "42",
    "null",
    "true",
    std::string("{\"a\":\"b\"}\0trailing", 18),
};

//! `body` with the value of `key` replaced by `value` (raw JSON text). Returns false when the key is absent.
bool ReplaceValue(const std::string& body, const std::string& key, const std::string& value, std::string& out)
{
    UniValue json;
    if (!json.read(body) || !json.isObject() || !json.exists(key)) return false;
    UniValue replaced(UniValue::VOBJ);
    for (const std::string& k : json.getKeys()) {
        if (k == key) {
            UniValue v;
            if (!v.read(value)) return false;
            replaced.pushKV(k, v);
        } else {
            replaced.pushKV(k, json[k]);
        }
    }
    out = replaced.write();
    return true;
}

//! `body` without `key`.
std::string RemoveKey(const std::string& body, const std::string& key)
{
    UniValue json;
    json.read(body);
    UniValue kept(UniValue::VOBJ);
    for (const std::string& k : json.getKeys()) {
        if (k != key) kept.pushKV(k, json[k]);
    }
    return kept.write();
}

template <typename Request, typename Parser>
void CheckRejected(Parser parse, const std::string& body, const std::string& expected_code)
{
    Request out;
    ApiError err;
    err.http_status = 0;
    bool ok{true};
    BOOST_CHECK_NO_THROW(ok = parse(body, out, err));
    BOOST_CHECK(!ok);
    BOOST_CHECK_EQUAL(err.http_status, 400);
    BOOST_CHECK_EQUAL(err.code, expected_code);
    BOOST_CHECK(!err.message.empty());
}

//! Every wrong JSON type for one field, a missing field, and every non-object body.
template <typename Request, typename Parser>
void CheckMalformed(Parser parse, const std::string& good_body, const std::vector<std::string>& string_fields, const std::vector<std::string>& number_fields)
{
    for (const std::string& body : NOT_AN_OBJECT) {
        CheckRejected<Request>(parse, body, "INVALID_JSON");
    }
    const std::vector<std::string> not_a_string{"1", "1.5", "true", "null", "[]", "[\"a\"]", "{}", "{\"a\":\"b\"}"};
    const std::vector<std::string> not_a_number{"\"1.5\"", "\"\"", "true", "null", "[]", "[1]", "{}"};
    for (const std::string& field : string_fields) {
        CheckRejected<Request>(parse, RemoveKey(good_body, field), "MISSING_PARAMETERS");
        for (const std::string& value : not_a_string) {
            std::string body;
            BOOST_REQUIRE(ReplaceValue(good_body, field, value, body));
            CheckRejected<Request>(parse, body, "INVALID_PARAMETER_TYPE");
        }
    }
    for (const std::string& field : number_fields) {
        CheckRejected<Request>(parse, RemoveKey(good_body, field), "MISSING_PARAMETERS");
        for (const std::string& value : not_a_number) {
            std::string body;
            BOOST_REQUIRE(ReplaceValue(good_body, field, value, body));
            CheckRejected<Request>(parse, body, "INVALID_PARAMETER_TYPE");
        }
        // A JSON number that does not fit a double: UniValue::get_real() throws on it.
        std::string body;
        BOOST_REQUIRE(ReplaceValue(good_body, field, "1e999", body));
        CheckRejected<Request>(parse, body, "INVALID_PARAMETER_VALUE");
        BOOST_REQUIRE(ReplaceValue(good_body, field, "-1e999", body));
        CheckRejected<Request>(parse, body, "INVALID_PARAMETER_VALUE");
    }
}

} // namespace

BOOST_AUTO_TEST_SUITE(o_mobile_api_request_tests)

BOOST_AUTO_TEST_CASE(json_object_body)
{
    for (const std::string& body : NOT_AN_OBJECT) {
        UniValue json;
        ApiError err;
        bool ok{true};
        BOOST_CHECK_NO_THROW(ok = ParseJSONObjectBody(body, json, err));
        BOOST_CHECK(!ok);
        BOOST_CHECK_EQUAL(err.http_status, 400);
        BOOST_CHECK_EQUAL(err.code, "INVALID_JSON");
    }
    UniValue json;
    ApiError err;
    BOOST_CHECK(ParseJSONObjectBody("{}", json, err));
    BOOST_CHECK(json.isObject());
}

BOOST_AUTO_TEST_CASE(register_well_formed)
{
    RegisterRequest out;
    ApiError err;
    BOOST_REQUIRE(ParseRegisterRequest(REGISTER_OK, out, err));
    BOOST_CHECK_EQUAL(out.publickey, "02aa");
    BOOST_CHECK_EQUAL(out.government_id, "X1");
    BOOST_CHECK_EQUAL(out.birth_currency, "OUSD");
    BOOST_CHECK_EQUAL(out.country_code, "US");
    BOOST_CHECK_EQUAL(out.identity_proof, "p");
}

BOOST_AUTO_TEST_CASE(register_malformed_body_is_a_400)
{
    CheckMalformed<RegisterRequest>(ParseRegisterRequest, REGISTER_OK,
                                    {"publickey", "government_id", "birth_currency", "country_code", "identity_proof"}, {});
}

BOOST_AUTO_TEST_CASE(submit_water_well_formed)
{
    SubmitWaterRequest out;
    ApiError err;
    BOOST_REQUIRE(ParseSubmitWaterRequest(WATER_ONLINE_OK, out, err));
    BOOST_CHECK_EQUAL(out.invite_id, "ab");
    BOOST_CHECK_EQUAL(out.currency, "USD");
    BOOST_CHECK_EQUAL(out.price, 1.25);
    BOOST_CHECK_EQUAL(out.source_type, "user_online");
    BOOST_CHECK_EQUAL(out.publickey, "02aa");
    BOOST_CHECK_EQUAL(out.proof_type, "url");
    BOOST_CHECK_EQUAL(out.proof_data, "https://example.org/w");

    SubmitWaterRequest offline;
    BOOST_REQUIRE(ParseSubmitWaterRequest(WATER_OFFLINE_OK, offline, err));
    BOOST_CHECK_EQUAL(offline.price, 2.0);
    BOOST_CHECK_EQUAL(offline.proof_type, "gps_photo");
    BOOST_CHECK_EQUAL(offline.proof_data, "48.1,2.3:ff");

    // image_hash is optional
    SubmitWaterRequest no_image;
    BOOST_REQUIRE(ParseSubmitWaterRequest(RemoveKey(WATER_OFFLINE_OK, "image_hash"), no_image, err));
    BOOST_CHECK_EQUAL(no_image.proof_data, "48.1,2.3");
}

BOOST_AUTO_TEST_CASE(submit_water_malformed_body_is_a_400)
{
    CheckMalformed<SubmitWaterRequest>(ParseSubmitWaterRequest, WATER_ONLINE_OK,
                                       {"invite_id", "currency", "source_type", "publickey", "source_url"}, {"price"});
    CheckMalformed<SubmitWaterRequest>(ParseSubmitWaterRequest, WATER_OFFLINE_OK,
                                       {"invite_id", "currency", "source_type", "publickey", "location"}, {"price"});
    // The optional field, when present, must be a string too
    for (const std::string value : {"1", "null", "[]", "{}", "true"}) {
        std::string body;
        BOOST_REQUIRE(ReplaceValue(WATER_OFFLINE_OK, "image_hash", value, body));
        CheckRejected<SubmitWaterRequest>(ParseSubmitWaterRequest, body, "INVALID_PARAMETER_TYPE");
    }
}

BOOST_AUTO_TEST_CASE(submit_exchange_well_formed)
{
    SubmitExchangeRequest out;
    ApiError err;
    BOOST_REQUIRE(ParseSubmitExchangeRequest(EXCHANGE_OK, out, err));
    BOOST_CHECK_EQUAL(out.invite_id, "ab");
    BOOST_CHECK_EQUAL(out.from_currency, "OUSD");
    BOOST_CHECK_EQUAL(out.to_currency, "USD");
    BOOST_CHECK_EQUAL(out.exchange_rate, 1.5);
    BOOST_CHECK_EQUAL(out.publickey, "02aa");
    BOOST_CHECK_EQUAL(out.proof_data, "");

    std::string with_url{EXCHANGE_OK};
    with_url.insert(with_url.size() - 1, R"(,"source_url":"https://example.org/r")");
    BOOST_REQUIRE(ParseSubmitExchangeRequest(with_url, out, err));
    BOOST_CHECK_EQUAL(out.proof_data, "https://example.org/r");
}

BOOST_AUTO_TEST_CASE(submit_exchange_malformed_body_is_a_400)
{
    CheckMalformed<SubmitExchangeRequest>(ParseSubmitExchangeRequest, EXCHANGE_OK,
                                          {"invite_id", "from_currency", "to_currency", "publickey"}, {"exchange_rate"});
    std::string with_url{EXCHANGE_OK};
    with_url.insert(with_url.size() - 1, R"(,"source_url":"u")");
    for (const std::string value : {"1", "null", "[]", "{}", "true"}) {
        std::string body;
        BOOST_REQUIRE(ReplaceValue(with_url, "source_url", value, body));
        CheckRejected<SubmitExchangeRequest>(ParseSubmitExchangeRequest, body, "INVALID_PARAMETER_TYPE");
    }
}

BOOST_AUTO_TEST_CASE(submit_answer_is_an_honest_not_implemented)
{
    const ApiError err{SubmitNotImplemented()};
    BOOST_CHECK_EQUAL(err.http_status, 501);
    BOOST_CHECK_EQUAL(err.http_status, HTTP_STATUS_NOT_IMPLEMENTED);
    BOOST_CHECK_EQUAL(err.code, "NOT_IMPLEMENTED");

    const UniValue json{ErrorToJSON(err)};
    BOOST_REQUIRE(json.isObject());
    BOOST_CHECK(json["success"].isFalse());
    BOOST_CHECK_EQUAL(json["error"].get_str(), "NOT_IMPLEMENTED");
    BOOST_CHECK(!json["message"].get_str().empty());
    // Nothing that a client could take for a sent transaction or an earned reward
    for (const char* key : {"txid", "measurement_id", "validation_passed", "validation_result", "reward_amount", "reward_currency"}) {
        BOOST_CHECK(!json.exists(key));
    }
    BOOST_CHECK_EQUAL(json.getKeys().size(), 3U);
}

BOOST_AUTO_TEST_SUITE_END()
