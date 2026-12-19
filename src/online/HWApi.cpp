#include "online/HWApi.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>

#include "cocos2d.h"
#include "network/HttpClient.h"
#include "online/Protocol.h"

USING_NS_CC;

namespace online {
namespace {

const char* const kSite = "https://totaljerkface.com/";
// Cloudflare keeps adding the exact User-Agent strings this client has shipped to its blocklist
// (OpenWheels/1.0, then the fixed official-client UAs), which produced a 403 "Just a moment..."
// page even though the API is unchanged. Build a plausible browser User-Agent from a wide pool
// once per launch instead, so we never reuse a known-blocked string.
const char* pick(const std::vector<const char*>& values, std::mt19937& rng) {
    std::uniform_int_distribution<size_t> dist(0, values.size() - 1);
    return values[dist(rng)];
}

std::string makeUserAgent() {
    std::random_device rd;
    std::mt19937 rng(rd() ^ static_cast<unsigned>(std::chrono::system_clock::now().time_since_epoch().count()));
#if (CC_TARGET_PLATFORM == CC_PLATFORM_ANDROID)
    static const std::vector<const char*> devices = {
        "Pixel 6", "Pixel 6 Pro", "Pixel 7", "Pixel 7 Pro", "Pixel 8", "Pixel 8 Pro", "Pixel 9",
        "SM-S901B", "SM-S911B", "SM-S921B", "SM-A536B", "SM-A546B", "moto g(60)",
        "moto g power (2023)", "CPH2451", "LE2123", "2201117TG", "V2207", "RMX3363"};
    static const std::vector<const char*> androidVersions = {"11", "12", "13", "14", "15", "16"};
    static const std::vector<const char*> chromeVersions = {"149", "150", "151", "152", "153", "154"};
    return "Mozilla/5.0 (Linux; Android " + std::string(pick(androidVersions, rng)) + "; " +
           pick(devices, rng) + ") AppleWebKit/537.36 (KHTML, like Gecko) Chrome/" +
           pick(chromeVersions, rng) + ".0.0.0 Mobile Safari/537.36";
#elif (CC_TARGET_PLATFORM == CC_PLATFORM_IOS)
    static const std::vector<const char*> iosVersions = {"17_6", "18_0", "18_1", "18_2"};
    static const std::vector<const char*> safariVersions = {"17.6", "18.0", "18.1", "18.2"};
    const size_t i = std::uniform_int_distribution<size_t>(0, iosVersions.size() - 1)(rng);
    const bool ipad = (rng() & 1) != 0;
    return std::string("Mozilla/5.0 (") + (ipad ? "iPad; CPU OS " : "iPhone; CPU iPhone OS ") +
           iosVersions[i] + " like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/" +
           safariVersions[i] + " Mobile/15E148 Safari/604.1";
#else
    static const std::vector<const char*> platforms = {"Windows NT 10.0; Win64; x64",
                                                       "Macintosh; Intel Mac OS X 10_15_7",
                                                       "X11; Linux x86_64"};
    static const std::vector<const char*> chromeVersions = {"149", "150", "151", "152", "153", "154"};
    return "Mozilla/5.0 (" + std::string(pick(platforms, rng)) +
           ") AppleWebKit/537.36 (KHTML, like Gecko) Chrome/" + pick(chromeVersions, rng) +
           ".0.0.0 Safari/537.36";
#endif
}

std::string& userAgentHeader() {
    static std::string header = "User-Agent: " + makeUserAgent();
    return header;
}

void rotateUserAgent() { userAgentHeader() = "User-Agent: " + makeUserAgent(); }

int g_lastStatus = 0;  // HTTP status of the latest response (for error messages)
const double kMinSpacingSeconds = 1.5;  // one request at a time; avoid Cloudflare/origin 0-byte throttling

double now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::string urlEncodeImpl(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else if (c == ' ') {
            out += '+';
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string form(std::initializer_list<std::pair<const char*, std::string>> fields) {
    std::string body;
    for (const auto& f : fields) {
        if (!body.empty()) body += '&';
        body += f.first;
        body += '=';
        body += urlEncodeImpl(f.second);
    }
    return body;
}

const char* sortName(SortBy s) {
    switch (s) {
        case SortBy::Newest: return "newest";
        case SortBy::Oldest: return "oldest";
        case SortBy::Plays: return "plays";
        default: return "rating";
    }
}

const char* uploadedName(Uploaded u) {
    switch (u) {
        case Uploaded::Today: return "today";
        case Uploaded::Week: return "week";
        case Uploaded::Month: return "month";
        default: return "anytime";
    }
}

// TextUtils.randomNumString(4, 8): 4-8 digits; the server counts the download as a play when
// the last digit is odd.
std::string ipTracking(bool countPlay) {
    static std::mt19937 rng((unsigned)time(nullptr));
    std::uniform_int_distribution<int> len(4, 8), d09(0, 9), d19(1, 9), d04(0, 4);
    const int n = len(rng);
    std::string s(1, (char)('0' + d19(rng)));
    for (int i = 1; i < n - 1; ++i) s += (char)('0' + d09(rng));
    s += (char)('0' + d04(rng) * 2 + (countPlay ? 1 : 0));
    return s;
}

// "failure:<reason>" or an HTML error page instead of data (online/Protocol.cpp).
bool serverError(const std::string& body, std::string* error) {
    return proto::classifyReply(body, g_lastStatus, error);
}

std::string cacheDir() { return FileUtils::getInstance()->getWritablePath() + "online/"; }

// Every word of the search term must appear (any order, any case).
bool matches(const OnlineLevelInfo& l, const LevelQuery& q) {
    if (q.searchBy == SearchBy::None || q.term.empty()) return true;
    return proto::termMatches(q.searchBy == SearchBy::Name ? l.name : l.authorName, q.term);
}

void sortLevels(std::vector<OnlineLevelInfo>& v, SortBy s) {
    std::stable_sort(v.begin(), v.end(), [s](const OnlineLevelInfo& a, const OnlineLevelInfo& b) {
        switch (s) {
            case SortBy::Newest: return a.published > b.published;
            case SortBy::Oldest: return a.published < b.published;
            case SortBy::Plays: return a.plays > b.plays;
            default: return a.rating > b.rating;
        }
    });
}

}  // namespace

struct HWApi::Pending {
    RequestId id = 0;
    std::string endpoint;
    std::string body;
    std::function<void(bool, const std::string&, const std::string&, int, const std::string&)> done;
    // ONLINE (PC addition): raw requests (account / replay modules)
    bool get = false;
    RawCallback raw;
    int retries = 0;       // 403 challenge retries, each with a fresh User-Agent
    int emptyRetries = 0;  // transient Cloudflare/origin HTTP 200 0-byte retries with backoff
};

// ONLINE (PC addition)
std::string HWApi::siteUrl() {
    static std::string base;
    if (base.empty()) {
        const char* env = std::getenv("OW_TJF_BASE");
        base = (env && *env) ? env : kSite;
        if (base.back() != '/') base += '/';
    }
    return base;
}

std::string HWApi::urlEncode(const std::string& s) { return urlEncodeImpl(s); }

bool HWApi::isServerError(const std::string& body, std::string* error) { return serverError(body, error); }

RequestId HWApi::request(const std::string& endpoint, const std::string& body, bool get, RawCallback callback) {
    const RequestId id = nextId();
    auto* p = new Pending();
    p->id = id;
    p->endpoint = endpoint;
    p->body = body;
    p->get = get;
    p->raw = [this, id, callback](const RawResponse& r) {
        if (isCancelled(id)) return;
        callback(r);
    };
    _queue.push_back(p);
    pump();
    return id;
}

HWApi* HWApi::getInstance() {
    static HWApi* instance = new HWApi();
    return instance;
}

HWApi::HWApi() {
    if (const char* f = std::getenv("OW_ONLINE_FIXTURES")) {
        _fixtures = f;
        if (!_fixtures.empty() && _fixtures.back() != '/' && _fixtures.back() != '\\') _fixtures += '/';
        log("HWApi: offline fixtures from %s", _fixtures.c_str());
    }
}

RequestId HWApi::nextId() { return _nextId++; }

bool HWApi::isCancelled(RequestId id) const {
    return id != 0 && std::find(_cancelled.begin(), _cancelled.end(), id) != _cancelled.end();
}

void HWApi::cancel(RequestId id) {
    if (!id) return;
    if (!isCancelled(id)) _cancelled.push_back(id);
    // Remove queued requests immediately so cancelled category switches and stale replay dwells
    // never stall or rate-limit the active request.
    auto it = _queue.begin();
    while (it != _queue.end()) {
        if ((*it)->id == id) {
            Pending* p = *it;
            std::fill(p->body.begin(), p->body.end(), '\0');
            p->body.clear();
            delete p;
            it = _queue.erase(it);
        } else {
            ++it;
        }
    }
}

void HWApi::cancelAll() {
    for (RequestId id = 1; id < _nextId; ++id) {
        if (!isCancelled(id)) _cancelled.push_back(id);
    }
    for (Pending* p : _queue) {
        std::fill(p->body.begin(), p->body.end(), '\0');
        p->body.clear();
        delete p;
    }
    _queue.clear();
}

void HWApi::post(RequestId id, const std::string& endpoint, const std::string& body,
                 std::function<void(bool, const std::string&, const std::string&, int, const std::string&)> done) {
    if (isCancelled(id)) return;
    auto* p = new Pending();
    p->id = id;
    p->endpoint = endpoint;
    p->body = body;
    p->done = std::move(done);
    _queue.push_back(p);
    pump();
}

void HWApi::pump() {
    if (_busy || _queue.empty()) return;
    const double wait = _nextAllowedTime - now();
    if (wait > 0) {
        Director::getInstance()->getScheduler()->schedule([this](float) { pump(); }, this, 0.0f, 0,
                                                          (float)wait, false, "hwapi_pump");
        return;
    }
    Pending* p = _queue.front();
    _queue.erase(_queue.begin());
    _busy = true;

    auto* request = new network::HttpRequest();
    // ONLINE (PC addition): OW_TJF_BASE, GET requests and the session cookie (account module).
    const std::string site = siteUrl();
    request->setUrl(site + p->endpoint);
    request->setRequestType(p->get ? network::HttpRequest::Type::GET : network::HttpRequest::Type::POST);
    const std::string origin = site.substr(0, site.size() - 1);  // siteUrl() always ends with '/'
    std::vector<std::string> headers = {userAgentHeader(),
                                        std::string("Referer: ") + site + "happy_wheels.tjf",
                                        "Accept: */*",
                                        "Accept-Language: en-US,en;q=0.9",
                                        "Origin: " + origin,
                                        "Sec-Fetch-Site: same-origin",
                                        "Sec-Fetch-Mode: cors",
                                        "Sec-Fetch-Dest: empty"};
    // Note: do NOT set Accept-Encoding manually on Android — HttpURLConnection disables
    // transparent gzip decompression when the header is set explicitly, which can deliver raw
    // compressed bytes (including deflate) to the binary record decryptor. Protocol::* still
    // decodes gzip/deflate using Content-Encoding as a fallback if any stack leaves it on.
    if (!p->get) headers.push_back("Content-Type: application/x-www-form-urlencoded");
    if (_cookieProvider) {
        const std::string cookie = _cookieProvider();
        if (!cookie.empty()) headers.push_back("Cookie: " + cookie);
    }
    request->setHeaders(headers);
    if (!p->get) request->setRequestData(p->body.data(), p->body.size());
    // Keep the body for a possible 403 challenge retry; it is wiped when the request finishes.
    request->setResponseCallback([this, p](network::HttpClient*, network::HttpResponse* response) {
        _busy = false;
        const double finishedAt = now();
        _lastRequestTime = finishedAt;
        _nextAllowedTime = std::max(_nextAllowedTime, finishedAt + kMinSpacingSeconds);
        RawResponse r;
        if (response && response->getResponseData())
            r.body.assign(response->getResponseData()->begin(), response->getResponseData()->end());
        if (response && response->getResponseHeader())
            r.headers.assign(response->getResponseHeader()->begin(), response->getResponseHeader()->end());
        if (response) r.status = response->getResponseCode();
        g_lastStatus = r.status;
        if (_headerObserver && !r.headers.empty()) _headerObserver(r.headers);
        r.ok = response && response->isSucceed();
        if (!r.ok) {
            r.error = "network error";
            if (response && response->getErrorBuffer() && response->getErrorBuffer()[0])
                r.error += std::string(": ") + response->getErrorBuffer();
            else if (response)
                r.error += " (HTTP " + std::to_string(response->getResponseCode()) + ")";
        }
        if (isCancelled(p->id)) {
            std::fill(p->body.begin(), p->body.end(), '\0');
            p->body.clear();
            delete p;
            pump();
            return;
        }
        // Cloudflare started challenging a previously good UA mid-session (or the random UA
        // picked at launch is on its deny list). Rotate and retry a couple of times before
        // giving up; the body is still intact for the retry.
        const bool challenge =
            r.status == 403 && (r.body.find("Just a moment") != std::string::npos ||
                                r.body.find("cf-chl") != std::string::npos ||
                                r.body.find("challenge-platform") != std::string::npos);
        if (challenge && p->retries < 2) {
            ++p->retries;
            rotateUserAgent();
            _queue.insert(_queue.begin(), p);
            pump();
            return;
        }
        // totaljerkface.com / Cloudflare intermittently drops requests with HTTP 200,
        // Content-Type: text/plain, Content-Length: 0 (no origin headers). Back off and retry.
        if (!p->raw && proto::isEmptyEdgeResponse((int)r.status, r.body, r.headers) && p->emptyRetries < 2) {
            ++p->emptyRetries;
            if (p->emptyRetries >= 2) rotateUserAgent();
            const double backoff = p->emptyRetries == 1 ? 2.5 : 5.0;
            _nextAllowedTime = std::max(_nextAllowedTime, finishedAt + backoff);
            log("HWApi: empty HTTP 200 from %s (retry %d/2 in %.1fs)", p->endpoint.c_str(), p->emptyRetries, backoff);
            _queue.insert(_queue.begin(), p);
            pump();
            return;
        }
        const std::string contentEncoding = proto::extractContentEncoding(r.headers);
        if (p->raw) {
            p->raw(r);
        } else {
            p->done(r.ok, r.error, r.body, (int)r.status, contentEncoding);
        }
        // The body may hold a password (login): wipe it once the request (and any retries) finish.
        std::fill(p->body.begin(), p->body.end(), '\0');
        p->body.clear();
        delete p;
        pump();
    });
    network::HttpClient::getInstance()->setTimeoutForConnect(15);
    network::HttpClient::getInstance()->setTimeoutForRead(60);
    network::HttpClient::getInstance()->send(request);
    request->release();
}

bool HWApi::parseLevelList(const std::string& body, std::vector<OnlineLevelInfo>& levels, int* page,
                           int* perPage, std::string* error) {
    return proto::parseLevelList(body, g_lastStatus, levels, page, perPage, error);
}

bool HWApi::parseLevelList(const std::string& body, int httpStatus, const std::string& contentEncoding,
                           std::vector<OnlineLevelInfo>& levels, int* page, int* perPage, std::string* error) {
    return proto::parseLevelList(body, httpStatus, contentEncoding, true, levels, page, perPage, error);
}

bool HWApi::parseLevelList(const std::string& body, int httpStatus, const std::string& contentEncoding,
                           bool allowEmpty, std::vector<OnlineLevelInfo>& levels, int* page, int* perPage,
                           std::string* error) {
    return proto::parseLevelList(body, httpStatus, contentEncoding, allowEmpty, levels, page, perPage, error);
}

bool HWApi::decryptRecord(const std::string& record, int authorId, std::string& xml, std::string* error) {
    return proto::decryptRecord(record, authorId, xml, error);
}

bool HWApi::decryptRecord(const std::string& record, int authorId, int httpStatus, const std::string& contentEncoding,
                          std::string& xml, std::string* error) {
    return proto::decryptRecord(record, authorId, httpStatus, contentEncoding, xml, error);
}

RequestId HWApi::listLevels(const LevelQuery& query, ListCallback callback) {
    const RequestId id = nextId();
    auto deliver = [this, id, callback](bool ok, const std::string& err, const std::vector<OnlineLevelInfo>& v,
                                        int pg, int pp) {
        if (std::find(_cancelled.begin(), _cancelled.end(), id) != _cancelled.end()) return;
        callback(ok, err, v, pg, pp);
    };
    if (!_fixtures.empty()) {
        // every list_*.xml fixture, filtered and sorted locally
        std::vector<OnlineLevelInfo> all;
        std::vector<std::string> files;
        FileUtils::getInstance()->listFilesRecursively(_fixtures, &files);
        for (const std::string& f : files) {
            const size_t slash = f.find_last_of("/\\");
            const std::string name = f.substr(slash + 1);
            if (name.compare(0, 5, "list_") != 0) continue;
            std::vector<OnlineLevelInfo> part;
            if (parseLevelList(FileUtils::getInstance()->getStringFromFile(f), part, nullptr, nullptr, nullptr))
                for (auto& l : part)
                    if (std::none_of(all.begin(), all.end(), [&](const OnlineLevelInfo& o) { return o.id == l.id; }))
                        all.push_back(l);
        }
        std::vector<OnlineLevelInfo> hits;
        for (auto& l : all)
            if (matches(l, query)) hits.push_back(l);
        sortLevels(hits, query.sortBy);
        Director::getInstance()->getScheduler()->performFunctionInCocosThread(
            [deliver, hits, query]() { deliver(true, std::string(), hits, query.page, 500); });
        return id;
    }
    std::string body;
    const std::string page = std::to_string(std::max(1, query.page));
    if (query.searchBy == SearchBy::None || query.term.empty()) {
        body = form({{"action", "get_all"}, {"page", page}, {"sortby", sortName(query.sortBy)},
                     {"uploaded", uploadedName(query.uploaded)}});
    } else {
        body = form({{"action", query.searchBy == SearchBy::Name ? "search_by_name" : "search_by_user"},
                     {"sterm", query.term}, {"page", page}, {"sortby", sortName(query.sortBy)},
                     {"uploaded", uploadedName(query.uploaded)}});
    }
    // Only searches may legitimately come back as a zero-byte 200; get_all (any period) sends <lvs/>
    // when empty, so a 0-byte 200 after retries means the request was dropped/rate-limited.
    const bool allowEmpty = (query.searchBy != SearchBy::None && !query.term.empty());
    post(id, "get_level.hw", body, [this, id, deliver, query, page, allowEmpty](bool ok, const std::string& err,
                                                                                 const std::string& data, int status,
                                                                                 const std::string& encoding) {
        std::vector<OnlineLevelInfo> levels;
        int pg = 1, pp = 0;
        std::string perr = err;
        if (ok) ok = parseLevelList(data, status, encoding, allowEmpty, levels, &pg, &pp, &perr);
        // The site answers multi-word searches ("Spinning Gears") with nothing at all: search for the
        // longest word instead and keep the levels that contain every word.
        const std::vector<std::string> ws = proto::splitWords(query.term);
        if (ok && levels.empty() && ws.size() > 1 && query.searchBy != SearchBy::None && !isCancelled(id)) {
            std::string longest = ws[0];
            for (const std::string& w : ws)
                if (w.size() > longest.size()) longest = w;
            const std::string retry = form({{"action", query.searchBy == SearchBy::Name ? "search_by_name" : "search_by_user"},
                                            {"sterm", longest}, {"page", page}, {"sortby", sortName(query.sortBy)},
                                            {"uploaded", uploadedName(query.uploaded)}});
            post(id, "get_level.hw", retry, [deliver, query](bool ok2, const std::string& err2, const std::string& data2,
                                                             int status2, const std::string& encoding2) {
                std::vector<OnlineLevelInfo> all, hits;
                int pg2 = 1, pp2 = 0;
                std::string perr2 = err2;
                if (ok2) ok2 = parseLevelList(data2, status2, encoding2, true, all, &pg2, &pp2, &perr2);
                for (auto& l : all)
                    if (matches(l, query)) hits.push_back(l);
                deliver(ok2, perr2, hits, pg2, pp2);
            });
            return;
        }
        deliver(ok, perr, levels, pg, pp);
    });
    return id;
}

RequestId HWApi::listFeatured(ListCallback callback) {
    const RequestId id = nextId();
    auto deliver = [this, id, callback](bool ok, const std::string& err, const std::vector<OnlineLevelInfo>& v,
                                        int pg, int pp) {
        if (std::find(_cancelled.begin(), _cancelled.end(), id) != _cancelled.end()) return;
        callback(ok, err, v, pg, pp);
    };
    if (!_fixtures.empty()) {
        LevelQuery q;
        return listLevels(q, callback);
    }
    post(id, "get_level.hw", form({{"action", "get_featured"}}),
         [deliver](bool ok, const std::string& err, const std::string& data, int status,
                   const std::string& encoding) {
             std::vector<OnlineLevelInfo> levels;
             int pg = 1, pp = 0;
             std::string perr = err;
             if (ok) ok = parseLevelList(data, status, encoding, false, levels, &pg, &pp, &perr);
             deliver(ok, perr, levels, pg, pp);
         });
    return id;
}

RequestId HWApi::getLevelInfo(int levelId, InfoCallback callback) {
    const RequestId id = nextId();
    auto deliver = [this, id, callback](bool ok, const std::string& err, const OnlineLevelInfo& l) {
        if (std::find(_cancelled.begin(), _cancelled.end(), id) != _cancelled.end()) return;
        callback(ok, err, l);
    };
    auto handle = [deliver, levelId](bool ok, const std::string& err, const std::string& data, int status,
                                     const std::string& encoding) {
        std::vector<OnlineLevelInfo> levels;
        std::string perr = err;
        if (ok) ok = parseLevelList(data, status, encoding, false, levels, nullptr, nullptr, &perr);
        if (ok && levels.empty()) {
            ok = false;
            perr = "level " + std::to_string(levelId) + " not found";
        }
        deliver(ok, perr, ok ? levels.front() : OnlineLevelInfo());
    };
    if (!_fixtures.empty()) {
        const std::string path = _fixtures + std::to_string(levelId) + ".meta.xml";
        const std::string data = FileUtils::getInstance()->getStringFromFile(path);
        Director::getInstance()->getScheduler()->performFunctionInCocosThread(
            [handle, data]() { handle(!data.empty(), "not in fixtures", data, 200, std::string()); });
        return id;
    }
    post(id, "get_level.hw", form({{"level_id", std::to_string(levelId)}, {"action", "get_level"}}), handle);
    return id;
}

bool HWApi::isCached(int levelId) const {
    return FileUtils::getInstance()->isFileExist(cacheDir() + std::to_string(levelId) + ".xml");
}

RequestId HWApi::downloadLevel(const OnlineLevelInfo& level, bool countPlay, LevelCallback callback) {
    const RequestId id = nextId();
    auto deliver = [this, id, callback](bool ok, const std::string& err, const std::string& xml) {
        if (std::find(_cancelled.begin(), _cancelled.end(), id) != _cancelled.end()) return;
        callback(ok, err, xml);
    };
    const std::string dir = cacheDir();
    const std::string fileName = std::to_string(level.id) + ".xml";
    const std::string cached = dir + fileName;
    if (FileUtils::getInstance()->isFileExist(cached)) {
        const std::string xml = FileUtils::getInstance()->getStringFromFile(cached);
        if (!xml.empty() && proto::looksLevelXml(xml) && !proto::classifyReply(xml, 0, nullptr)) {
            Director::getInstance()->getScheduler()->performFunctionInCocosThread(
                [deliver, xml]() { deliver(true, std::string(), xml); });
            return id;
        }
        // Corrupt or truncated cache entry (e.g. interrupted write on mobile): remove and re-fetch.
        log("HWApi: removing corrupt cached level %s (%zu bytes)", cached.c_str(), xml.size());
        FileUtils::getInstance()->removeFile(cached);
    }
    const int authorId = level.authorId;
    auto handle = [deliver, authorId, dir, fileName, cached](bool ok, const std::string& err,
                                                             const std::string& data, int status,
                                                             const std::string& encoding) {
        std::string xml, derr = err;
        if (ok) ok = decryptRecord(data, authorId, status, encoding, xml, &derr);
        if (ok) {
            FileUtils* fu = FileUtils::getInstance();
            if (fu->isDirectoryExist(dir) || fu->createDirectory(dir)) {
                const std::string tmpName = fileName + ".tmp";
                const std::string tmpPath = dir + tmpName;
                if (fu->writeStringToFile(xml, tmpPath)) {
                    if (!fu->renameFile(dir, tmpName, fileName)) {
                        fu->removeFile(tmpPath);
                        log("HWApi: failed to rename temp cache %s -> %s", tmpPath.c_str(), cached.c_str());
                    }
                } else {
                    log("HWApi: failed to write cache file %s", tmpPath.c_str());
                }
            } else {
                log("HWApi: failed to create cache directory %s", dir.c_str());
            }
        }
        deliver(ok, derr, xml);
    };
    if (!_fixtures.empty()) {
        Data d = FileUtils::getInstance()->getDataFromFile(_fixtures + std::to_string(level.id) + ".record.bin");
        std::string data;
        if (!d.isNull()) data.assign(reinterpret_cast<const char*>(d.getBytes()), (size_t)d.getSize());
        Director::getInstance()->getScheduler()->performFunctionInCocosThread(
            [handle, data]() { handle(!data.empty(), "not in fixtures", data, 200, std::string()); });
        return id;
    }
    post(id, "get_level.hw",
         form({{"level_id", std::to_string(level.id)}, {"action", "get_record"}, {"ip_tracking", ipTracking(countPlay)}}),
         handle);
    return id;
}

}  // namespace online
