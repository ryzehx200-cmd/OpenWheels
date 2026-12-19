#include "online/Protocol.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include <openssl/blowfish.h>
#include <zlib.h>

#include "tinyxml2/tinyxml2.h"

namespace online {
namespace proto {

namespace {

const char* const kKeyPrefix = "eatshit";
const unsigned char kIV[8] = {'a', 'b', 'c', 'd', '1', '2', '3', '4'};

bool inflateStream(const std::string& in, int windowBits, std::string& out) {
    z_stream zs;
    std::memset(&zs, 0, sizeof zs);
    if (inflateInit2(&zs, windowBits) != Z_OK) return false;
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.data()));
    zs.avail_in = (uInt)in.size();
    std::string result;
    char buf[65536];
    int rc;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof buf;
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) break;
        result.append(buf, sizeof buf - zs.avail_out);
    } while (rc != Z_STREAM_END);
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) return false;
    out.swap(result);
    return true;
}

std::string lowerAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

// 1f 8b 08 = gzip deflate member. (Raw zlib streams are only tried when Content-Encoding says deflate.)
bool looksGzip(const std::string& s) {
    return s.size() > 18 && (unsigned char)s[0] == 0x1f && (unsigned char)s[1] == 0x8b &&
           (unsigned char)s[2] == 0x08;
}

bool decodeContentEncoding(const std::string& raw, const std::string& contentEncoding, std::string& out,
                           std::string* error) {
    const std::string enc = lowerAscii(contentEncoding);
    if (enc.find("gzip") != std::string::npos || enc.find("x-gzip") != std::string::npos || looksGzip(raw)) {
        if (inflateStream(raw, 16 + MAX_WBITS, out)) return true;
        // If Content-Encoding explicitly claimed gzip and inflation failed, don't feed corrupt bytes onward.
        if (enc.find("gzip") != std::string::npos) {
            if (error) *error = "failed to decompress gzip HTTP response (" + std::to_string(raw.size()) + " bytes)";
            return false;
        }
        out = raw;
        return true;
    }
    if (enc.find("deflate") != std::string::npos) {
        if (inflateStream(raw, MAX_WBITS, out) || inflateStream(raw, -MAX_WBITS, out)) return true;
        if (error) *error = "failed to decompress deflate HTTP response (" + std::to_string(raw.size()) + " bytes)";
        return false;
    }
    if (enc.find("br") != std::string::npos || enc.find("zstd") != std::string::npos) {
        if (error) *error = "unsupported HTTP Content-Encoding: " + contentEncoding;
        return false;
    }
    out = raw;
    return true;
}

// Bytes that are not valid UTF-8 are taken as Latin-1 (what the site stores), valid sequences stay.
std::string toValidUtf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        bool ok = len != 0 && i + len <= s.size();
        for (size_t k = 1; ok && k < len; ++k) ok = ((unsigned char)s[i + k] & 0xC0) == 0x80;
        if (ok && len == 2 && c < 0xC2) ok = false;  // overlong
        if (ok) {
            out.append(s, i, len);
            i += len;
        } else {  // Latin-1 byte -> U+0080..U+00FF
            out += (char)(0xC0 | (c >> 6));
            out += (char)(0x80 | (c & 0x3F));
            ++i;
        }
    }
    return out;
}

bool startsWithNoCase(const std::string& s, size_t at, const char* what) {
    const size_t n = std::strlen(what);
    if (at + n > s.size()) return false;
    for (size_t i = 0; i < n; ++i) {
        char a = s[at + i], b = what[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

bool looksHtml(const std::string& body) {
    size_t i = body.find_first_not_of(" \t\r\n");
    if (i == std::string::npos) return false;
    return startsWithNoCase(body, i, "<!doctype") || startsWithNoCase(body, i, "<html") ||
           lowerAscii(body.substr(i, 400)).find("<html") != std::string::npos;
}

// Drops characters XML cannot hold and escapes '&' that does not start an entity (outside CDATA).
std::string repairXml(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool cdata = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (!cdata && s.compare(i, 9, "<![CDATA[") == 0) {
            cdata = true;
            out += "<![CDATA[";
            i += 8;
            continue;
        }
        if (cdata && s.compare(i, 3, "]]>") == 0) {
            cdata = false;
            out += "]]>";
            i += 2;
            continue;
        }
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') continue;
        if (c == '&' && !cdata) {
            const size_t semi = s.find(';', i);
            const std::string ent = semi == std::string::npos ? std::string() : s.substr(i + 1, semi - i - 1);
            const bool known = !ent.empty() && ent.size() <= 8 &&
                               (ent == "amp" || ent == "lt" || ent == "gt" || ent == "quot" || ent == "apos" ||
                                (ent[0] == '#' && ent.size() > 1));
            if (!known) {
                out += "&amp;";
                continue;
            }
        }
        out += (char)c;
    }
    return out;
}

std::string decodeEntities(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            const size_t semi = s.find(';', i);
            if (semi != std::string::npos && semi - i <= 8) {
                const std::string e = s.substr(i + 1, semi - i - 1);
                if (e == "amp") { out += '&'; i = semi; continue; }
                if (e == "lt") { out += '<'; i = semi; continue; }
                if (e == "gt") { out += '>'; i = semi; continue; }
                if (e == "quot") { out += '"'; i = semi; continue; }
                if (e == "apos") { out += '\''; i = semi; continue; }
                if (e.size() > 1 && e[0] == '#') {
                    const long cp = e[1] == 'x' ? std::strtol(e.c_str() + 2, nullptr, 16) : std::strtol(e.c_str() + 1, nullptr, 10);
                    if (cp > 0 && cp < 0x110000) {
                        if (cp < 0x80) out += (char)cp;
                        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                        i = semi;
                        continue;
                    }
                }
            }
        }
        out += s[i];
    }
    return out;
}

std::string attrValue(const std::string& tag, const char* name) {
    const std::string key = std::string(" ") + name + "=\"";
    const size_t at = tag.find(key);
    if (at == std::string::npos) return std::string();
    const size_t from = at + key.size();
    const size_t to = tag.find('"', from);
    if (to == std::string::npos) return std::string();
    return decodeEntities(tag.substr(from, to - from));
}

void fillLevel(OnlineLevelInfo& l, const std::string& id, const std::string& ui, const std::string& rg,
               const std::string& vs, const std::string& ps, const std::string& pc) {
    l.id = std::atoi(id.c_str());
    l.authorId = std::atoi(ui.c_str());
    l.rating = (float)std::atof(rg.c_str());
    l.votes = std::atoi(vs.c_str());
    l.plays = std::atoi(ps.c_str());
    l.character = std::atoi(pc.c_str());
}

// Last resort: read <lv ...> tags one by one, whatever the rest of the document looks like.
bool scanLevels(const std::string& body, std::vector<OnlineLevelInfo>& levels, int* page, int* perPage) {
    const size_t lvs = body.find("<lvs");
    if (lvs == std::string::npos) return false;
    const size_t lvsEnd = body.find('>', lvs);
    if (lvsEnd != std::string::npos) {
        const std::string head = body.substr(lvs, lvsEnd - lvs);
        if (page) *page = std::max(1, std::atoi(attrValue(head, "pg").c_str()));
        if (perPage) *perPage = std::atoi(attrValue(head, "pp").c_str());
    }
    for (size_t at = body.find("<lv ", lvs); at != std::string::npos; at = body.find("<lv ", at + 4)) {
        const size_t end = body.find('>', at);
        if (end == std::string::npos) break;
        const std::string tag = body.substr(at, end - at);
        OnlineLevelInfo l;
        fillLevel(l, attrValue(tag, "id"), attrValue(tag, "ui"), attrValue(tag, "rg"), attrValue(tag, "vs"),
                  attrValue(tag, "ps"), attrValue(tag, "pc"));
        l.name = attrValue(tag, "ln");
        l.authorName = attrValue(tag, "un");
        l.published = attrValue(tag, "dp");
        const size_t next = body.find("<lv ", end);
        const size_t cd = body.find("<![CDATA[", end);
        if (cd != std::string::npos && (next == std::string::npos || cd < next)) {
            const size_t cdEnd = body.find("]]>", cd);
            if (cdEnd != std::string::npos) l.comment = body.substr(cd + 9, cdEnd - cd - 9);
        }
        if (l.id) levels.push_back(l);
    }
    return true;
}

bool readList(const std::string& body, std::vector<OnlineLevelInfo>& levels, int* page, int* perPage) {
    tinyxml2::XMLDocument doc;
    if (doc.Parse(body.c_str(), body.size()) != tinyxml2::XML_SUCCESS) return false;
    tinyxml2::XMLElement* lvs = doc.FirstChildElement("lvs");
    if (!lvs) return false;
    if (page) {
        *page = 1;
        lvs->QueryIntAttribute("pg", page);
    }
    if (perPage) {
        *perPage = 0;
        lvs->QueryIntAttribute("pp", perPage);
    }
    for (tinyxml2::XMLElement* lv = lvs->FirstChildElement("lv"); lv; lv = lv->NextSiblingElement("lv")) {
        OnlineLevelInfo l;
        lv->QueryIntAttribute("id", &l.id);
        lv->QueryIntAttribute("ui", &l.authorId);
        lv->QueryFloatAttribute("rg", &l.rating);
        lv->QueryIntAttribute("vs", &l.votes);
        lv->QueryIntAttribute("ps", &l.plays);
        lv->QueryIntAttribute("pc", &l.character);
        if (const char* s = lv->Attribute("ln")) l.name = s;
        if (const char* s = lv->Attribute("un")) l.authorName = s;
        if (const char* s = lv->Attribute("dp")) l.published = s;
        if (tinyxml2::XMLElement* uc = lv->FirstChildElement("uc"))
            if (const char* s = uc->GetText()) l.comment = s;
        if (l.id) levels.push_back(l);
    }
    return true;
}

std::string snippet(const std::string& body) {
    std::string s;
    for (size_t i = 0; i < body.size() && s.size() < 60; ++i) {
        const unsigned char c = (unsigned char)body[i];
        s += (c >= 0x20 && c < 0x7f) ? (char)c : '.';
    }
    return s;
}

std::string extractHeader(const std::string& headers, const char* headerName) {
    const std::string want = lowerAscii(headerName);
    size_t pos = 0;
    while (pos < headers.size()) {
        size_t end = headers.find('\n', pos);
        if (end == std::string::npos) end = headers.size();
        std::string line = headers.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if (colon != std::string::npos) {
            const std::string name = lowerAscii(line.substr(0, colon));
            if (name == want) {
                std::string val = line.substr(colon + 1);
                const size_t a = val.find_first_not_of(" \t");
                if (a == std::string::npos) return std::string();
                const size_t b = val.find_last_not_of(" \t");
                return lowerAscii(val.substr(a, b - a + 1));
            }
        }
        pos = end + 1;
    }
    return std::string();
}

std::string emptyResponseError(int httpStatus) {
    const std::string status = httpStatus > 0 ? "HTTP " + std::to_string(httpStatus) + ", " : std::string();
    return "totaljerkface.com returned an empty response (" + status +
           "0 bytes). The server may be rate-limiting requests; wait a moment and try again.";
}

}  // namespace

std::string extractContentEncoding(const std::string& headers) {
    return extractHeader(headers, "content-encoding");
}

bool isEmptyEdgeResponse(int httpStatus, const std::string& body, const std::string& headers) {
    if (httpStatus != 200 || !body.empty()) return false;
    // A genuine origin response (even an empty <lvs/>) carries Access-Control-Allow-Origin and/or
    // cf-cache-status; edge-dropped 0-byte 200s from Cloudflare lack both.
    if (!extractHeader(headers, "access-control-allow-origin").empty()) return false;
    if (!extractHeader(headers, "cf-cache-status").empty()) return false;
    const std::string server = extractHeader(headers, "server");
    const std::string cfRay = extractHeader(headers, "cf-ray");
    return server.find("cloudflare") != std::string::npos || !cfRay.empty();
}

bool looksLevelXml(const std::string& xml) {
    size_t i = 0;
    if (xml.size() >= 3 && (unsigned char)xml[0] == 0xEF && (unsigned char)xml[1] == 0xBB && (unsigned char)xml[2] == 0xBF)
        i = 3;
    i = xml.find_first_not_of(" \t\r\n", i);
    if (i == std::string::npos || xml[i] != '<') return false;
    return xml.find("<levelXML", i) != std::string::npos || xml.find("<info", i) != std::string::npos;
}

std::string normalizeReply(const std::string& raw) {
    return normalizeReply(raw, std::string());
}

std::string normalizeReply(const std::string& raw, const std::string& contentEncoding) {
    std::string body;
    if (!decodeContentEncoding(raw, contentEncoding, body, nullptr)) body = raw;
    if (body.size() >= 3 && (unsigned char)body[0] == 0xEF && (unsigned char)body[1] == 0xBB && (unsigned char)body[2] == 0xBF)
        body.erase(0, 3);
    const size_t first = body.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) body.clear();  // only whitespace
    else if (first > 0) body.erase(0, first);
    return toValidUtf8(body);
}

bool classifyReply(const std::string& body, int httpStatus, std::string* error) {
    const std::string status = httpStatus > 0 ? " (HTTP " + std::to_string(httpStatus) + ")" : std::string();
    const std::string head = body.substr(0, 64);
    if (head.find("failure") != std::string::npos) {
        if (error) *error = "server: " + body.substr(0, 80);
        return true;
    }
    if (looksHtml(body)) {
        const bool challenge = body.find("Just a moment") != std::string::npos || body.find("cf-chl") != std::string::npos ||
                               body.find("challenge-platform") != std::string::npos ||
                               body.find("cf-mitigated") != std::string::npos;
        if (error)
            *error = challenge ? "totaljerkface.com's bot protection blocked the request" + status +
                                     ". Try again later or from another network."
                               : "server returned an error page" + status;
        return true;
    }
    return false;
}

bool parseLevelList(const std::string& rawBody, int httpStatus, std::vector<OnlineLevelInfo>& levels, int* page,
                    int* perPage, std::string* error) {
    return parseLevelList(rawBody, httpStatus, std::string(), true, levels, page, perPage, error);
}

bool parseLevelList(const std::string& rawBody, int httpStatus, const std::string& contentEncoding,
                    std::vector<OnlineLevelInfo>& levels, int* page, int* perPage, std::string* error) {
    return parseLevelList(rawBody, httpStatus, contentEncoding, true, levels, page, perPage, error);
}

bool parseLevelList(const std::string& rawBody, int httpStatus, const std::string& contentEncoding,
                    bool allowEmpty, std::vector<OnlineLevelInfo>& levels, int* page, int* perPage,
                    std::string* error) {
    levels.clear();
    std::string decoded;
    std::string decErr;
    if (!decodeContentEncoding(rawBody, contentEncoding, decoded, &decErr)) {
        if (error) {
            *error = decErr;
            if (httpStatus > 0) *error += " (HTTP " + std::to_string(httpStatus) + ")";
        }
        return false;
    }
    const std::string body = normalizeReply(decoded, std::string());
    if (classifyReply(body, httpStatus, error)) return false;
    if (body.empty()) {
        if (!allowEmpty) {
            if (error) *error = emptyResponseError(httpStatus);
            return false;
        }
        // Some multi-word searches come back as a zero-byte 200.
        if (page) *page = 1;
        if (perPage) *perPage = 0;
        return true;
    }
    if (readList(body, levels, page, perPage)) return true;
    levels.clear();
    if (readList(repairXml(body), levels, page, perPage)) return true;
    levels.clear();
    if (scanLevels(body, levels, page, perPage)) return true;
    if (error) {
        *error = "unreadable level list";
        if (httpStatus > 0) *error += " (HTTP " + std::to_string(httpStatus) + ")";
        *error += ", " + std::to_string(rawBody.size()) + " bytes, starts: \"" + snippet(body) + "\"";
    }
    return false;
}

bool decryptRecord(const std::string& rawRecord, int authorId, std::string& xml, std::string* error) {
    return decryptRecord(rawRecord, authorId, 0, std::string(), xml, error);
}

bool decryptRecord(const std::string& rawRecord, int authorId, int httpStatus, const std::string& contentEncoding,
                   std::string& xml, std::string* error) {
    const std::string status = httpStatus > 0 ? " (HTTP " + std::to_string(httpStatus) + ")" : std::string();
    std::string record;
    std::string decErr;
    if (!decodeContentEncoding(rawRecord, contentEncoding, record, &decErr)) {
        if (error) *error = decErr + status;
        return false;
    }
    std::string err;
    if (classifyReply(record, httpStatus, &err)) {
        if (error) *error = err;
        return false;
    }
    if (record.empty()) {
        if (error) *error = emptyResponseError(httpStatus);
        return false;
    }
    if (record.size() % 8 != 0) {
        if (error) {
            *error = "level data is damaged" + status + " (" + std::to_string(record.size()) + " bytes)";
        }
        return false;
    }
    const std::string key = kKeyPrefix + std::to_string(authorId);
    BF_KEY bfKey;
    BF_set_key(&bfKey, (int)key.size(), reinterpret_cast<const unsigned char*>(key.data()));
    std::vector<unsigned char> plain(record.size());
    unsigned char iv[8];
    std::memcpy(iv, kIV, 8);
    BF_cbc_encrypt(reinterpret_cast<const unsigned char*>(record.data()), plain.data(), (long)record.size(), &bfKey, iv,
                   BF_DECRYPT);
    const unsigned pad = plain.back();
    if (pad < 1 || pad > 8) {
        if (error) {
            *error = "level data could not be decrypted" + status + " (" + std::to_string(record.size()) + " bytes)";
        }
        return false;
    }
    for (size_t i = plain.size() - pad; i < plain.size(); ++i) {
        if (plain[i] != pad) {
            if (error) {
                *error = "level data could not be decrypted" + status + " (" + std::to_string(record.size()) + " bytes)";
            }
            return false;
        }
    }
    plain.resize(plain.size() - pad);
    std::string packed(reinterpret_cast<const char*>(plain.data()), plain.size());
    std::string out;
    if (!inflateStream(packed, MAX_WBITS, out) && !inflateStream(packed, -MAX_WBITS, out)) {
        if (error) {
            *error = "level data could not be unpacked" + status + " (" + std::to_string(packed.size()) + " bytes)";
        }
        return false;
    }
    // Strip optional UTF-8 BOM so XML parsers always see '<' first.
    if (out.size() >= 3 && (unsigned char)out[0] == 0xEF && (unsigned char)out[1] == 0xBB && (unsigned char)out[2] == 0xBF) {
        out.erase(0, 3);
    }
    if (!looksLevelXml(out)) {
        if (error) {
            *error = "level data is not valid level XML" + status + " (" + std::to_string(out.size()) +
                     " bytes, starts: \"" + snippet(out) + "\")";
        }
        return false;
    }
    xml.swap(out);
    return true;
}

std::string encryptRecord(const std::string& xml, int authorId) {
    uLongf packedSize = compressBound((uLong)xml.size());
    std::string packed(packedSize, '\0');
    compress(reinterpret_cast<Bytef*>(&packed[0]), &packedSize, reinterpret_cast<const Bytef*>(xml.data()), (uLong)xml.size());
    packed.resize(packedSize);
    const unsigned pad = 8 - (unsigned)(packed.size() % 8);
    packed.append(pad, (char)pad);
    const std::string key = kKeyPrefix + std::to_string(authorId);
    BF_KEY bfKey;
    BF_set_key(&bfKey, (int)key.size(), reinterpret_cast<const unsigned char*>(key.data()));
    std::string out(packed.size(), '\0');
    unsigned char iv[8];
    std::memcpy(iv, kIV, 8);
    BF_cbc_encrypt(reinterpret_cast<const unsigned char*>(packed.data()), reinterpret_cast<unsigned char*>(&out[0]),
                   (long)packed.size(), &bfKey, iv, BF_ENCRYPT);
    return out;
}

std::vector<std::string> splitWords(const std::string& term) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : term) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool termMatches(const std::string& hay, const std::string& term) {
    const std::string h = lowerAscii(hay);
    for (const std::string& w : splitWords(term))
        if (h.find(lowerAscii(w)) == std::string::npos) return false;
    return true;
}

}  // namespace proto
}  // namespace online
