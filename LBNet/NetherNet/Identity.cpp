#include "Identity.h"
#include "../../LBBNet/Packets/Base64Url.h"
#include "../../LBBNet/Packets/JsonLite.h"
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/pem.h>
#include <openssl/sha.h>
#include <openssl/bn.h>
#include <cstdio>
#include <cctype>
#include <ctime>
#include <iostream>
#include <mutex>
#include <vector>

// EC_KEY is "deprecated" in OpenSSL 3 but still fully supported and is by far
// the smallest way to do P-384 + ECDSA with raw r||s output (what JWS needs).
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

using namespace std;

namespace nethernet {

static EC_KEY* g_key = nullptr;
static string g_x, g_y;  // base64url of the public key coordinates (JWK)
static mutex g_keyMutex;

static const int kCoordBytes = 48;  // P-384

static string bnToB64Url(const BIGNUM* bn) {
    vector<uint8_t> buf(kCoordBytes);
    BN_bn2binpad(bn, buf.data(), kCoordBytes);
    return base64UrlEncode(buf);
}

static bool computePublicJwk() {
    const EC_POINT* pub = EC_KEY_get0_public_key(g_key);
    const EC_GROUP* grp = EC_KEY_get0_group(g_key);
    BIGNUM* x = BN_new();
    BIGNUM* y = BN_new();
    bool ok = EC_POINT_get_affine_coordinates(grp, pub, x, y, nullptr) == 1;
    if (ok) {
        g_x = bnToB64Url(x);
        g_y = bnToB64Url(y);
    }
    BN_free(x);
    BN_free(y);
    return ok;
}

bool loadOrCreateServerKey(const string& path) {
    lock_guard<mutex> lock(g_keyMutex);
    if (g_key) return true;

    if (FILE* f = fopen(path.c_str(), "r")) {
        g_key = PEM_read_ECPrivateKey(f, nullptr, nullptr, nullptr);
        fclose(f);
        if (g_key && EC_GROUP_get_curve_name(EC_KEY_get0_group(g_key)) == NID_secp384r1 &&
            computePublicJwk()) {
            cout << "[NetherNet] Loaded server identity key from " << path << "\n";
            return true;
        }
        cout << "[NetherNet] " << path << " is not a usable P-384 key - generating a new one\n";
        if (g_key) { EC_KEY_free(g_key); g_key = nullptr; }
    }

    g_key = EC_KEY_new_by_curve_name(NID_secp384r1);
    if (!g_key || EC_KEY_generate_key(g_key) != 1 || !computePublicJwk()) {
        cout << "[NetherNet] ERROR: could not generate the server identity key\n";
        if (g_key) { EC_KEY_free(g_key); g_key = nullptr; }
        return false;
    }
    if (FILE* f = fopen(path.c_str(), "w")) {
        PEM_write_ECPrivateKey(f, g_key, nullptr, nullptr, 0, nullptr, nullptr);
        fclose(f);
        cout << "[NetherNet] Generated a NEW server identity key -> " << path
             << " (back this file up; players trust the key, not the address)\n";
    } else {
        cout << "[NetherNet] WARNING: could not save " << path
             << " - the key will change on every restart and players will be re-prompted\n";
    }
    return true;
}

string serverKeyFingerprint() {
    lock_guard<mutex> lock(g_keyMutex);
    if (!g_key) return "";
    // Fingerprint of the uncompressed public point (x||y), purely informational.
    vector<uint8_t> xy = base64UrlDecode(g_x);
    vector<uint8_t> yy = base64UrlDecode(g_y);
    xy.insert(xy.end(), yy.begin(), yy.end());
    uint8_t digest[SHA256_DIGEST_LENGTH];
    SHA256(xy.data(), xy.size(), digest);
    static const char* hex = "0123456789ABCDEF";
    string out;
    for (int i = 0; i < SHA256_DIGEST_LENGTH; i++) {
        if (i) out += ':';
        out += hex[digest[i] >> 4];
        out += hex[digest[i] & 15];
    }
    return out;
}

// ES384 over `input` -> raw r||s (96 bytes), base64url. Caller holds g_keyMutex.
static string signEs384(const string& input) {
    uint8_t digest[SHA384_DIGEST_LENGTH];
    SHA384(reinterpret_cast<const uint8_t*>(input.data()), input.size(), digest);
    ECDSA_SIG* sig = ECDSA_do_sign(digest, sizeof(digest), g_key);
    if (!sig) return "";
    const BIGNUM *r = nullptr, *s = nullptr;
    ECDSA_SIG_get0(sig, &r, &s);
    vector<uint8_t> raw(kCoordBytes * 2);
    BN_bn2binpad(r, raw.data(), kCoordBytes);
    BN_bn2binpad(s, raw.data() + kCoordBytes, kCoordBytes);
    ECDSA_SIG_free(sig);
    return base64UrlEncode(raw);
}

static string b64u(const string& s) {
    return base64UrlEncode(vector<uint8_t>(s.begin(), s.end()));
}

static string jsonEscape(const string& s) {
    string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else o += c;
    }
    return o;
}

// Splits SDP into lines, tolerating both \r\n and \n.
static vector<string> splitLines(const string& sdp) {
    vector<string> lines;
    size_t pos = 0;
    while (pos < sdp.size()) {
        size_t nl = sdp.find('\n', pos);
        string line = sdp.substr(pos, nl == string::npos ? string::npos : nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        if (nl == string::npos) break;
        pos = nl + 1;
    }
    return lines;
}

// Canonical JSON of every a=fingerprint line, in SDP order (guide section 5.1):
//   {"fingerprint":[{"algorithm":"sha-256","digest":"AA:BB:..."}]}
static string canonicalFingerprintJson(const string& sdp) {
    string out = "{\"fingerprint\":[";
    bool first = true;
    for (const string& line : splitLines(sdp)) {
        if (line.rfind("a=fingerprint:", 0) != 0) continue;
        string rest = line.substr(14);
        size_t sp = rest.find(' ');
        if (sp == string::npos) continue;
        if (!first) out += ',';
        first = false;
        out += "{\"algorithm\":\"" + jsonEscape(rest.substr(0, sp)) +
               "\",\"digest\":\"" + jsonEscape(rest.substr(sp + 1)) + "\"}";
    }
    out += "]}";
    return out;
}

string addServerIdentity(const string& answerSdp) {
    lock_guard<mutex> lock(g_keyMutex);
    if (!g_key) return "";

    // --- server identity JWT: standard self-signed JWT, `cpk` = our JWK ---
    time_t now = time(nullptr);
    string header = "{\"alg\":\"ES384\",\"typ\":\"JWT\"}";
    string payload =
        "{\"cpk\":{\"crv\":\"P-384\",\"kty\":\"EC\",\"x\":\"" + g_x + "\",\"y\":\"" + g_y + "\"},"
        "\"exp\":" + to_string((long long)now + 10LL * 365 * 24 * 3600) + ","
        "\"iat\":" + to_string((long long)now) + ","
        "\"iss\":\"LBCore\"}";
    string signingInput = b64u(header) + "." + b64u(payload);
    string jwtSig = signEs384(signingInput);
    if (jwtSig.empty()) return "";
    string jwt = signingInput + "." + jwtSig;

    // --- detached JWS over the answer's fingerprints: header..signature ---
    string jwsHeader = "{\"alg\":\"ES384\"}";
    string fpJson = canonicalFingerprintJson(answerSdp);
    string jwsInput = b64u(jwsHeader) + "." + b64u(fpJson);
    string jwsSig = signEs384(jwsInput);
    if (jwsSig.empty()) return "";
    string detached = b64u(jwsHeader) + ".." + jwsSig;

    // --- envelope: base64( {"assertion":"<json string>","idp":{...}} ) ---
    string assertion = "{\"fingerprints\":\"" + detached + "\",\"token\":\"" + jwt + "\"}";
    string envelope = "{\"assertion\":\"" + jsonEscape(assertion) +
                      "\",\"idp\":{\"domain\":\"lbcore.local\",\"protocol\":\"default\"}}";
    string identityLine = "a=identity:" +
        base64Encode(vector<uint8_t>(envelope.begin(), envelope.end()));

    // Insert as a session-level attribute right before the first m= line.
    const string eol = (answerSdp.find("\r\n") != string::npos) ? "\r\n" : "\n";
    size_t mPos = answerSdp.find(eol + "m=");
    if (mPos == string::npos) return "";
    mPos += eol.size();
    string out = answerSdp;
    out.insert(mPos, identityLine + eol);
    return out;
}

ClientAssertionInfo extractAndStripClientIdentity(string& offerSdp) {
    ClientAssertionInfo info;
    const string eol = (offerSdp.find("\r\n") != string::npos) ? "\r\n" : "\n";
    string result;
    for (const string& line : splitLines(offerSdp)) {
        if (line.rfind("a=identity:", 0) == 0) {
            info.present = true;
            vector<uint8_t> raw = base64Decode(line.substr(11));
            string envelope(raw.begin(), raw.end());
            // The assertion is JSON nested inside a JSON string, so its quotes
            // are escaped. Rather than unescape, locate the JWT directly: it
            // is the base64url text starting "eyJ" after the word "token".
            size_t t = envelope.find("token");
            size_t j = (t == string::npos) ? string::npos : envelope.find("eyJ", t);
            if (j != string::npos) {
                size_t e = j;
                while (e < envelope.size() &&
                       (isalnum((unsigned char)envelope[e]) || envelope[e] == '-' ||
                        envelope[e] == '_' || envelope[e] == '.')) e++;
                string jwt = envelope.substr(j, e - j);
                size_t d1 = jwt.find('.');
                size_t d2 = (d1 == string::npos) ? string::npos : jwt.find('.', d1 + 1);
                if (d2 != string::npos) {
                    vector<uint8_t> p = base64UrlDecode(jwt.substr(d1 + 1, d2 - d1 - 1));
                    string claims(p.begin(), p.end());
                    info.tokenPayloadPreview = claims.substr(0, 240);
                    for (const char* k : {"displayName", "xname", "name"}) {
                        info.displayName = jsonExtractString(claims, k);
                        if (!info.displayName.empty()) break;
                    }
                }
            }
            continue;  // drop this line
        }
        result += line + eol;
    }
    offerSdp = result;
    return info;
}

}  // namespace nethernet
