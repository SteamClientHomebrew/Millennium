#pragma once

using CURL = void;
using CURLcode = int;
struct curl_slist
{
    int unused;
};

constexpr CURLcode CURLE_OK = 0;
constexpr long CURLAUTH_BASIC = 1;

enum
{
    CURLOPT_URL = 1,
    CURLOPT_WRITEFUNCTION,
    CURLOPT_WRITEDATA,
    CURLOPT_HEADERFUNCTION,
    CURLOPT_HEADERDATA,
    CURLOPT_TIMEOUT,
    CURLOPT_USERAGENT,
    CURLOPT_FOLLOWLOCATION,
    CURLOPT_SSL_VERIFYPEER,
    CURLOPT_SSL_VERIFYHOST,
    CURLOPT_NOSIGNAL,
    CURLOPT_HTTPHEADER,
    CURLOPT_POST,
    CURLOPT_POSTFIELDS,
    CURLOPT_POSTFIELDSIZE,
    CURLOPT_CUSTOMREQUEST,
    CURLOPT_NOBODY,
    CURLOPT_USERPWD,
    CURLOPT_HTTPAUTH,
    CURLOPT_PROXY,
};

enum
{
    CURLINFO_RESPONSE_CODE = 1,
};

inline CURL* curl_easy_init() { return nullptr; }
template <typename... Args> inline CURLcode curl_easy_setopt(CURL*, int, Args&&...) { return CURLE_OK; }
inline CURLcode curl_easy_perform(CURL*) { return CURLE_OK; }
template <typename T> inline CURLcode curl_easy_getinfo(CURL*, int, T*) { return CURLE_OK; }
inline void curl_easy_cleanup(CURL*) {}
inline const char* curl_easy_strerror(CURLcode) { return "stub"; }
inline curl_slist* curl_slist_append(curl_slist* list, const char*) { return list; }
inline void curl_slist_free_all(curl_slist*) {}
