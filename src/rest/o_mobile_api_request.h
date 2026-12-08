// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_REST_O_MOBILE_API_REQUEST_H
#define BITCOIN_REST_O_MOBILE_API_REQUEST_H

#include <string>

class UniValue;

/**
 * Request-body parsing of the mobile REST API (rest/o_mobile_api.cpp).
 *
 * The HTTP worker threads have no exception handler around a REST handler: an
 * exception that leaves a handler ends the node (std::terminate). Every body
 * field is therefore type-checked here before it is read, and none of these
 * functions throws: a malformed body gives `false` and an ApiError to answer.
 *
 * Kept free of node / HTTP server dependencies so that it can be unit tested
 * (test/o_mobile_api_request_tests.cpp).
 */
namespace OMobileApi {

/** HTTP 501. Not part of enum HTTPStatusCode (rpc/protocol.h). */
inline constexpr int HTTP_STATUS_NOT_IMPLEMENTED{501};

struct ApiError {
    int http_status{400};
    std::string code;
    std::string message;
};

/** The JSON object every error answer of the mobile API carries. */
UniValue ErrorToJSON(const ApiError& err);

struct RegisterRequest {
    std::string publickey;
    std::string government_id;
    std::string birth_currency;
    std::string country_code;
    std::string identity_proof;
};

struct SubmitWaterRequest {
    std::string invite_id;
    std::string currency;
    double price{0.0};
    std::string source_type;
    std::string publickey;
    std::string proof_type;
    std::string proof_data;
};

struct SubmitExchangeRequest {
    std::string invite_id;
    std::string from_currency;
    std::string to_currency;
    double exchange_rate{0.0};
    std::string publickey;
    std::string proof_data;
};

/** Body -> JSON object. False (HTTP 400) on an empty body, invalid JSON or JSON that is not an object. */
bool ParseJSONObjectBody(const std::string& body, UniValue& json, ApiError& err);

/** POST /rest/api/v1/users/register */
bool ParseRegisterRequest(const std::string& body, RegisterRequest& out, ApiError& err);

/** POST /rest/api/v1/measurements/submit/water-price */
bool ParseSubmitWaterRequest(const std::string& body, SubmitWaterRequest& out, ApiError& err);

/** POST /rest/api/v1/measurements/submit/exchange-rate */
bool ParseSubmitExchangeRequest(const std::string& body, SubmitExchangeRequest& out, ApiError& err);

/**
 * The answer of both measurement submit endpoints: no code path creates the
 * measurement transaction yet, so they say so (HTTP 501) instead of answering
 * success with a made-up transaction id.
 */
ApiError SubmitNotImplemented();

} // namespace OMobileApi

#endif // BITCOIN_REST_O_MOBILE_API_REQUEST_H
