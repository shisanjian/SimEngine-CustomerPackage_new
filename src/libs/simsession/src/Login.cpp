/**
 * @file Login.cpp
 * @brief 显控库或主机库的登录过程。钥匙、组帧和会话号都在这个文件里。
 *
 * 显控库包含 Login.h。主机库定义 SIMSESSION_HOST 后包含 HostLogin.h。
 */

#if defined(SIMSESSION_HOST)
#include "simsession/HostLogin.h"
#else
#include "simsession/Login.h"
#endif

#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

namespace simsession {
namespace {

std::string osslError(void) {
    const unsigned long code = ERR_get_error();
    if (code == 0) {
        return "OpenSSL 调用失败";
    }
    char text[256];
    ERR_error_string_n(code, text, sizeof(text));
    return text;
}

BIO *pemBio(const std::string &pem, std::string *error) {
    BIO *bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    if ((!(bio)) && (error)) {
        *error = "无法读取 PEM";
    }
    return bio;
}

std::string bioToString(BIO *bio) {
    char *data = nullptr;
    const long length = BIO_get_mem_data(bio, &data);
    if ((length <= 0) || (!(data))) {
        return std::string();
    }
    return std::string(data, static_cast<std::size_t>(length));
}

class EcKey {
public:
    EcKey(void) : pkey_(nullptr) {}
    ~EcKey(void) {
        if (pkey_) {
            EVP_PKEY_free(pkey_);
        }
    }

    bool generate(std::string *error) {
        EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, 0);
        if (!(ctx)) {
            if (error) {
                *error = osslError();
            }
            return false;
        }
        EVP_PKEY *created = nullptr;
        const bool ok = (EVP_PKEY_keygen_init(ctx) == 1) && 
                        (EVP_PKEY_CTX_set_ec_paramgen_curve_nid(ctx, NID_X9_62_prime256v1) == 1) && 
                        (EVP_PKEY_keygen(ctx, &created) == 1) && (created);
        EVP_PKEY_CTX_free(ctx);
        if (!(ok)) {
            if (created) {
                EVP_PKEY_free(created);
            }
            if (error) {
                *error = osslError();
            }
            return false;
        }
        if (pkey_) {
            EVP_PKEY_free(pkey_);
        }
        pkey_ = created;
        return true;
    }

    bool loadPrivatePem(const std::string &pem, std::string *error) {
        BIO *bio = pemBio(pem, error);
        if (!(bio)) {
            return false;
        }
        EC_KEY *ec = PEM_read_bio_ECPrivateKey(bio, 0, 0, 0);
        BIO_free(bio);
        if (!(ec)) {
            if (error) {
                *error = osslError();
            }
            return false;
        }
        return takeEc(ec, error);
    }

    bool loadPublicPem(const std::string &pem, std::string *error) {
        BIO *bio = pemBio(pem, error);
        if (!(bio)) {
            return false;
        }
        EC_KEY *ec = PEM_read_bio_EC_PUBKEY(bio, 0, 0, 0);
        BIO_free(bio);
        if (!(ec)) {
            if (error) {
                *error = osslError();
            }
            return false;
        }
        return takeEc(ec, error);
    }

    std::string privatePem(std::string *error) const {
        EC_KEY *ec = pkey_ ? EVP_PKEY_get0_EC_KEY(pkey_) : nullptr;
        if ((!(ec)) || (!(EC_KEY_get0_private_key(ec)))) {
            if (error) {
                *error = "没有私钥";
            }
            return std::string();
        }
        BIO *bio = BIO_new(BIO_s_mem());
        const int rc = PEM_write_bio_ECPrivateKey(bio, ec, 0, 0, 0, 0, 0);
        std::string text = rc == 1 ? bioToString(bio) : std::string();
        BIO_free(bio);
        if ((text.empty()) && (error)) {
            *error = osslError();
        }
        return text;
    }

    std::string publicPem(std::string *error) const {
        EC_KEY *ec = pkey_ ? EVP_PKEY_get0_EC_KEY(pkey_) : nullptr;
        if (!(ec)) {
            if (error) {
                *error = "没有公钥";
            }
            return std::string();
        }
        BIO *bio = BIO_new(BIO_s_mem());
        const int rc = PEM_write_bio_EC_PUBKEY(bio, ec);
        std::string text = rc == 1 ? bioToString(bio) : std::string();
        BIO_free(bio);
        if ((text.empty()) && (error)) {
            *error = osslError();
        }
        return text;
    }

    bool exportPublicRaw(unsigned char out[65], std::string *error) const {
        EC_KEY *ec = pkey_ ? EVP_PKEY_get0_EC_KEY(pkey_) : nullptr;
        if ((!(ec)) || (!(EC_KEY_get0_public_key(ec)))) {
            if (error) {
                *error = "没有公钥";
            }
            return false;
        }
        const std::size_t wrote = EC_POINT_point2oct(EC_KEY_get0_group(ec), EC_KEY_get0_public_key(ec),
                                                     POINT_CONVERSION_UNCOMPRESSED, out, 65, 0);
        if (wrote != 65) {
            if (error) {
                *error = "公钥长度不是 65 字节";
            }
            return false;
        }
        return true;
    }

    bool importPublicRaw(const unsigned char in[65], std::string *error) {
        EC_KEY *ec = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
        if (!(ec)) {
            if (error) {
                *error = osslError();
            }
            return false;
        }
        EC_POINT *point = EC_POINT_new(EC_KEY_get0_group(ec));
        const int parsed = (point) && (EC_POINT_oct2point(EC_KEY_get0_group(ec), point, in, 65, 0) == 1) && 
                           EC_KEY_set_public_key(ec, point) == 1;
        if (point) {
            EC_POINT_free(point);
        }
        if (!(parsed)) {
            EC_KEY_free(ec);
            if (error) {
                *error = "公钥点无效";
            }
            return false;
        }
        return takeEc(ec, error);
    }

    bool hasPrivate(void) const {
        EC_KEY *ec = pkey_ ? EVP_PKEY_get0_EC_KEY(pkey_) : nullptr;
        return (ec) && (EC_KEY_get0_private_key(ec));
    }

    EVP_PKEY *pkey(void) const { return pkey_; }

private:
    EcKey(const EcKey &);
    EcKey &operator=(const EcKey &);

    bool takeEc(EC_KEY *ec, std::string *error) {
        EVP_PKEY *created = EVP_PKEY_new();
        if ((!(created)) || (EVP_PKEY_set1_EC_KEY(created, ec) != 1)) {
            if (created) {
                EVP_PKEY_free(created);
            }
            EC_KEY_free(ec);
            if (error) {
                *error = osslError();
            }
            return false;
        }
        EC_KEY_free(ec);
        if (pkey_) {
            EVP_PKEY_free(pkey_);
        }
        pkey_ = created;
        return true;
    }

    EVP_PKEY *pkey_;
};

bool randomBytes(unsigned char *out, int length, std::string *error) {
    if ((!(out)) || (length <= 0) || (RAND_bytes(out, length) != 1)) {
        if (error) {
            *error = osslError();
        }
        return false;
    }
    return true;
}

bool sha256Bytes(const std::string &data, unsigned char out[32], std::string *error) {
    if (!(SHA256(reinterpret_cast<const unsigned char *>(data.data()), data.size(), out))) {
        if (error) {
            *error = "SHA-256 失败";
        }
        return false;
    }
    return true;
}

bool ecdhSecret(const EcKey &mine, const EcKey &peer, std::string *secret, std::string *error) {
    if (!(secret)) {
        return false;
    }
    if ((!(mine.hasPrivate())) || (!(peer.pkey()))) {
        if (error) {
            *error = "ECDH 缺少私钥或对方公钥";
        }
        return false;
    }
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(mine.pkey(), 0);
    if ((!(ctx)) || (EVP_PKEY_derive_init(ctx) != 1) || (EVP_PKEY_derive_set_peer(ctx, peer.pkey()) != 1)) {
        if (ctx) {
            EVP_PKEY_CTX_free(ctx);
        }
        if (error) {
            *error = osslError();
        }
        return false;
    }
    std::size_t length = 0;
    if ((EVP_PKEY_derive(ctx, 0, &length) != 1) || (length == 0) || (length > 256)) {
        EVP_PKEY_CTX_free(ctx);
        if (error) {
            *error = osslError();
        }
        return false;
    }
    std::vector<unsigned char> buffer(length);
    if (EVP_PKEY_derive(ctx, &buffer[0], &length) != 1) {
        EVP_PKEY_CTX_free(ctx);
        if (error) {
            *error = osslError();
        }
        return false;
    }
    EVP_PKEY_CTX_free(ctx);
    secret->assign(reinterpret_cast<const char *>(&buffer[0]), length);
    return true;
}

bool deriveLoginKey(const EcKey &mine, const EcKey &peer, const unsigned char pub[kPublicKeyBytes],
                    unsigned char out[kKeyBytes], std::string *error) {
    std::string secret;
    if (!(ecdhSecret(mine, peer, &secret, error))) {
        return false;
    }
    const std::string nonce(reinterpret_cast<const char *>(pub), kPublicKeyBytes);
    const bool ok = sha256Bytes(secret + nonce + "simsession-session-v1", out, error);
    for (std::size_t i = 0; i < secret.size(); ++i) {
        secret[i] = 0;
    }
    secret.clear();
    return ok;
}

void wipeBytes(unsigned char *p, std::size_t n) {
    if (!(p)) {
        return;
    }
    for (std::size_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

void wipeString(std::string *s) {
    if (!(s)) {
        return;
    }
    for (std::size_t i = 0; i < s->size(); ++i) {
        (*s)[i] = 0;
    }
    s->clear();
}

bool sealFrame(Cipher *cipher, const unsigned char key[kKeyBytes], const unsigned char *plain, std::size_t plainLen,
               unsigned char *message, std::size_t messageCap, std::size_t *messageLen, std::string *error) {
    if (messageLen) {
        *messageLen = 0;
    }
    if ((!(message)) || (!(messageLen)) || (!(key)) || (plainLen > kSealPlainBytes)) {
        if (error) {
            *error = plainLen > kSealPlainBytes ? "数据过长" : "没有输出缓冲区";
        }
        return false;
    }
    if ((plainLen > 0) && (!(plain))) {
        if (error) {
            *error = "没有明文";
        }
        return false;
    }
    if (messageCap < kIvBytes + plainLen + kTagBytes) {
        if (error) {
            *error = "缓冲区不够";
        }
        return false;
    }
    Cipher *use = cipher ? cipher : &defaultCipher();
    unsigned char iv[kIvBytes];
    if (!(randomBytes(iv, static_cast<int>(kIvBytes), error))) {
        return false;
    }
    for (std::size_t i = 0; i < kIvBytes; ++i) {
        message[i] = iv[i];
    }
    std::size_t sealedLen = 0;
    static const unsigned char kEmpty = 0;
    if (!(use->encrypt(key, iv, nullptr, 0, plainLen == 0 ? &kEmpty : plain, plainLen, message + kIvBytes,
                      messageCap - kIvBytes, &sealedLen, error))) {
        wipeBytes(message, kIvBytes + plainLen + kTagBytes);
        wipeBytes(iv, kIvBytes);
        return false;
    }
    *messageLen = kIvBytes + sealedLen;
    wipeBytes(iv, kIvBytes);
    return true;
}

bool openFrame(Cipher *cipher, const unsigned char key[kKeyBytes], const unsigned char *message,
               std::size_t messageLen, unsigned char *plain, std::size_t plainCap, std::size_t *plainLen,
               std::string *error) {
    if (plainLen) {
        *plainLen = 0;
    }
    if ((!(message)) || (!(plainLen)) || (messageLen < kIvBytes + kTagBytes)) {
        if (error) {
            *error = "密文长度不对";
        }
        return false;
    }
    const unsigned char *iv = message;
    const unsigned char *blob = iv + kIvBytes;
    const std::size_t blobLen = messageLen - kIvBytes;
    Cipher *use = cipher ? cipher : &defaultCipher();
    return use->decrypt(key, iv, 0, 0, blob, blobLen, plain, plainCap, plainLen, error);
}

void appendU16(std::string *out, unsigned value) {
    out->push_back(static_cast<char>((value) & (0xFF)));
    out->push_back(static_cast<char>(((value) >> (8)) & (0xFF)));
}

bool takeU16(const std::string &in, std::size_t *at, unsigned *value) {
    if (*at + 2 > in.size()) {
        return false;
    }
    const unsigned char b0 = static_cast<unsigned char>(in[*at]);
    const unsigned char b1 = static_cast<unsigned char>(in[*at + 1]);
    *value = (b0) | ((static_cast<unsigned>(b1)) << (8));
    *at += 2;
    return true;
}

bool takeRaw(const std::string &in, std::size_t *at, std::size_t n, std::string *out) {
    if (*at + n > in.size()) {
        return false;
    }
    out->assign(in, *at, n);
    *at += n;
    return true;
}

bool packLoginPlain(const std::string &username, const std::string &password, std::string *out, std::string *error) {
    if ((!(out)) || (username.empty()) || (username.size() > kUserNameMaxBytes) || (password.empty()) || (password.size() > kPasswordMaxBytes)) {
        if (error) {
            *error = "用户名或口令无效";
        }
        return false;
    }
    out->clear();
    appendU16(out, static_cast<unsigned>(username.size()));
    out->append(username);
    appendU16(out, static_cast<unsigned>(password.size()));
    out->append(password);
    out->resize(kLoginPlainBytes, '\0');
    return true;
}

bool restZeros(const std::string &plain, std::size_t at) {
    for (; at < plain.size(); ++at) {
        if (plain[at] != '\0') {
            return false;
        }
    }
    return true;
}

bool unpackLoginPlain(const std::string &plain, std::string *username, std::string *password, std::string *error) {
    std::size_t at = 0;
    unsigned n = 0;
    if ((!(username)) || (!(password)) || (plain.size() != kLoginPlainBytes) || (!(takeU16(plain, &at, &n))) || (n == 0) || (n > kUserNameMaxBytes) || (!(takeRaw(plain, &at, n, username))) || (!(takeU16(plain, &at, &n))) || (n == 0) || (n > kPasswordMaxBytes) || (!(takeRaw(plain, &at, n, password)))) {
        if (error) {
            *error = "用户名或口令无效";
        }
        return false;
    }
    if (!(restZeros(plain, at))) {
        if (error) {
            *error = "用户名或口令无效";
        }
        return false;
    }
    return true;
}

bool packLoginAckPlain(bool ok, const unsigned char sessionId[kSessionIdBytes], std::string *out, std::string *error) {
    if ((!(out)) || ((ok) && (!(sessionId)))) {
        if (error) {
            *error = "没有会话号";
        }
        return false;
    }
    out->clear();
    out->push_back(ok ? 1 : 0);
    if (ok) {
        out->append(reinterpret_cast<const char *>(sessionId), kSessionIdBytes);
    }
    out->resize(kLoginAckPlainBytes, '\0');
    return true;
}

bool unpackLoginAckPlain(const std::string &plain, bool *ok, unsigned char sessionId[kSessionIdBytes],
                         std::string *error) {
    if ((!(ok)) || (!(sessionId)) || (plain.size() != kLoginAckPlainBytes)) {
        if (error) {
            *error = "登录应答无效";
        }
        return false;
    }
    *ok = plain[0] == 1;
    if (*ok) {
        for (std::size_t i = 0; i < kSessionIdBytes; ++i) {
            sessionId[i] = static_cast<unsigned char>(plain[1 + i]);
        }
        return true;
    }
    if (!(restZeros(plain, 1))) {
        if (error) {
            *error = "登录应答无效";
        }
        return false;
    }
    wipeBytes(sessionId, kSessionIdBytes);
    return true;
}

struct StoredSession {
    unsigned char id[kSessionIdBytes];
};

std::mutex g_sessionsLock;
std::vector<StoredSession> g_sessions;

bool sameId(const unsigned char *a, const unsigned char *b) { return std::memcmp(a, b, kSessionIdBytes) == 0; }

void rememberSession(const unsigned char sessionId[kSessionIdBytes]) {
    if (!(sessionId)) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_sessionsLock);
    for (const StoredSession &item : g_sessions) {
        if (sameId(item.id, sessionId)) {
            return;
        }
    }
    StoredSession item;
    (void)std::memcpy(item.id, sessionId, kSessionIdBytes);
    g_sessions.push_back(item);
}

std::string readFile(const std::string &path, std::string *error) {
    std::ifstream in(path.c_str(), std::ios::binary);
    if (!(in)) {
        if (error) {
            *error = "打不开钥匙文件: " + path;
        }
        return std::string();
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

}  // namespace

bool sessionExists(const unsigned char sessionId[kSessionIdBytes]) {
    if (!(sessionId)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_sessionsLock);
    for (const StoredSession &item : g_sessions) {
        if (sameId(item.id, sessionId)) {
            return true;
        }
    }
    return false;
}

bool forgetSession(const unsigned char sessionId[kSessionIdBytes]) {
    if (!(sessionId)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_sessionsLock);
    for (std::size_t i = 0; i < g_sessions.size(); ++i) {
        if (!(sameId(g_sessions[i].id, sessionId))) {
            continue;
        }
        wipeBytes(g_sessions[i].id, kSessionIdBytes);
        g_sessions.erase(g_sessions.begin() + static_cast<std::vector<StoredSession>::difference_type>(i));
        return true;
    }
    return false;
}

bool sealLogin(const std::string &hostPublicPem, const std::string &username, const std::string &password,
               unsigned char message[kLoginMessageBytes], unsigned char sessionKey[kKeyBytes], std::string *error,
               Cipher *cipher) {
    if (sessionKey) {
        wipeBytes(sessionKey, kKeyBytes);
    }
    if (message) {
        wipeBytes(message, kLoginMessageBytes);
    }
    if ((!(message)) || (!(sessionKey))) {
        if (error) {
            *error = "没有输出缓冲区";
        }
        return false;
    }
    EcKey hostPub;
    if ((!(hostPub.loadPublicPem(hostPublicPem, error))) || (hostPub.publicPem(0).empty())) {
        return false;
    }
    EcKey ephemeral;
    std::string plain;
    if ((!(ephemeral.generate(error))) || (!(ephemeral.exportPublicRaw(message, error)))) {
        return false;
    }
    if (!(deriveLoginKey(ephemeral, hostPub, message, sessionKey, error))) {
        wipeBytes(sessionKey, kKeyBytes);
        wipeBytes(message, kLoginMessageBytes);
        return false;
    }
    std::size_t written = 0;
    if ((!(packLoginPlain(username, password, &plain, error))) || (!(sealFrame(cipher, sessionKey, reinterpret_cast<const unsigned char *>(plain.data()), plain.size(),
                   message + kPublicKeyBytes, kMaxLoginCipherBytes, &written, error))) || (written != kMaxLoginCipherBytes)) {
        wipeBytes(sessionKey, kKeyBytes);
        wipeBytes(message, kLoginMessageBytes);
        wipeString(&plain);
        return false;
    }
    wipeString(&plain);
    return true;
}

bool openLoginAck(const unsigned char sessionKey[kKeyBytes], const unsigned char message[kMaxLoginAckCipherBytes],
                  bool *ok, unsigned char sessionId[kSessionIdBytes], std::string *error, Cipher *cipher) {
    if (ok) {
        *ok = false;
    }
    if (sessionId) {
        wipeBytes(sessionId, kSessionIdBytes);
    }
    if ((!(sessionKey)) || (!(message)) || (!(sessionId))) {
        if (error) {
            *error = "没有输出缓冲区";
        }
        return false;
    }
    unsigned char plain[kLoginAckPlainBytes];
    std::size_t plainLen = 0;
    if (!(openFrame(cipher, sessionKey, message, kMaxLoginAckCipherBytes, plain, sizeof(plain), &plainLen, error))) {
        return false;
    }
    const std::string view(reinterpret_cast<const char *>(plain), plainLen);
    const bool parsed = unpackLoginAckPlain(view, ok, sessionId, error);
    wipeBytes(plain, plainLen);
    if ((parsed) && (ok) && (*ok)) {
        rememberSession(sessionId);
    }
    return parsed;
}

bool seal(const unsigned char sessionKey[kKeyBytes], const unsigned char plain[kSealPlainBytes],
          unsigned char message[kMaxMessageBytes]) {
    if (message) {
        wipeBytes(message, kMaxMessageBytes);  // 先清掉输出，失败时不留下半截密文
    }
    if ((!(sessionKey)) || (!(plain)) || (!(message))) {
        return false;
    }
    std::size_t written = 0;  // 密封后实际写出的字节数，必须正好是 156
    // 正文按调用方给的 128 字节原样加密。算法用默认的，不向外写失败原因。
    if ((!(sealFrame(nullptr, sessionKey, plain, kSealPlainBytes, message, kMaxMessageBytes, &written, nullptr))) || (written != kMaxMessageBytes)) {
        wipeBytes(message, kMaxMessageBytes);
        return false;
    }
    return true;
}

bool open(const unsigned char sessionKey[kKeyBytes], const unsigned char message[kMaxMessageBytes],
          unsigned char plain[kSealPlainBytes]) {
    if (plain) {
        wipeBytes(plain, kSealPlainBytes);  // 先清掉输出，失败时不留下半截正文
    }
    if ((!(sessionKey)) || (!(message)) || (!(plain))) {
        return false;
    }
    std::size_t plainLen = 0;  // 解开后的正文长度，必须正好是 128
    if ((!(openFrame(nullptr, sessionKey, message, kMaxMessageBytes, plain, kSealPlainBytes, &plainLen, nullptr))) || (plainLen != kSealPlainBytes)) {
        wipeBytes(plain, kSealPlainBytes);
        return false;
    }
    return true;
}

bool generateKeyPair(std::string *privatePem, std::string *publicPem, std::string *error) {
    if ((!(privatePem)) || (!(publicPem))) {
        if (error) {
            *error = "没有输出缓冲区";
        }
        return false;
    }
    privatePem->clear();
    publicPem->clear();
    EcKey key;
    if (!(key.generate(error))) {
        return false;
    }
    *privatePem = key.privatePem(error);
    *publicPem = key.publicPem(0);
    if ((privatePem->empty()) || (publicPem->empty())) {
        wipeString(privatePem);
        wipeString(publicPem);
        if ((error) && (error->empty())) {
            *error = "没有钥匙";
        }
        return false;
    }
    return true;
}

bool loadPrivatePemFile(const std::string &path, std::string *privatePem, std::string *publicPem,
                        std::string *error) {
    if ((!(privatePem)) || (!(publicPem))) {
        if (error) {
            *error = "没有输出缓冲区";
        }
        return false;
    }
    const std::string pem = readFile(path, error);
    if (pem.empty()) {
        return false;
    }
    EcKey key;
    if ((!(key.loadPrivatePem(pem, error))) || (!(key.hasPrivate()))) {
        return false;
    }
    *privatePem = key.privatePem(error);
    *publicPem = key.publicPem(0);
    if ((privatePem->empty()) || (publicPem->empty())) {
        wipeString(privatePem);
        wipeString(publicPem);
        if ((error) && (error->empty())) {
            *error = "没有钥匙";
        }
        return false;
    }
    return true;
}

bool savePemFile(const std::string &path, const std::string &pem, std::string *error) {
    std::ofstream out(path.c_str(), (std::ios::binary) | (std::ios::trunc));
    if (!(out)) {
        if (error) {
            *error = "写不了钥匙文件: " + path;
        }
        return false;
    }
    out << pem;
    if (!(out)) {
        if (error) {
            *error = "写不了钥匙文件: " + path;
        }
        return false;
    }
    return true;
}

bool makeSessionId(unsigned char out[kSessionIdBytes], std::string *error) {
    if (!(out)) {
        if (error) {
            *error = "没有输出缓冲区";
        }
        return false;
    }
    return randomBytes(out, static_cast<int>(kSessionIdBytes), error);
}

bool openLogin(const std::string &hostPrivatePem, const unsigned char message[kLoginMessageBytes],
               std::string *username, std::string *password, unsigned char sessionKey[kKeyBytes], std::string *error,
               Cipher *cipher) {
    if (sessionKey) {
        wipeBytes(sessionKey, kKeyBytes);
    }
    if (username) {
        username->clear();
    }
    if (password) {
        password->clear();
    }
    if ((!(message)) || (!(username)) || (!(password)) || (!(sessionKey))) {
        if (error) {
            *error = "没有输出缓冲区";
        }
        return false;
    }
    const unsigned char *ephemeralPub = message;
    const unsigned char *cipherText = message + kPublicKeyBytes;
    EcKey hostKey;
    if ((!(hostKey.loadPrivatePem(hostPrivatePem, error))) || (!(hostKey.hasPrivate()))) {
        return false;
    }
    EcKey peerPub;
    if (!(peerPub.importPublicRaw(ephemeralPub, error))) {
        return false;
    }
    if (!(deriveLoginKey(hostKey, peerPub, ephemeralPub, sessionKey, error))) {
        wipeBytes(sessionKey, kKeyBytes);
        return false;
    }
    unsigned char body[kLoginPlainBytes];
    std::size_t bodyLen = 0;
    if (!(openFrame(cipher, sessionKey, cipherText, kMaxLoginCipherBytes, body, sizeof(body), &bodyLen, error))) {
        wipeBytes(sessionKey, kKeyBytes);
        return false;
    }
    const std::string view(reinterpret_cast<const char *>(body), bodyLen);
    const bool parsed = unpackLoginPlain(view, username, password, error);
    wipeBytes(body, bodyLen);
    if (!(parsed)) {
        wipeBytes(sessionKey, kKeyBytes);
        wipeString(username);
        wipeString(password);
    }
    return parsed;
}

bool sealLoginAck(const unsigned char sessionKey[kKeyBytes], bool ok, const unsigned char sessionId[kSessionIdBytes],
                  unsigned char message[kMaxLoginAckCipherBytes], std::string *error, Cipher *cipher) {
    if (message) {
        wipeBytes(message, kMaxLoginAckCipherBytes);
    }
    if (!(sessionKey)) {
        if (error) {
            *error = "没有会话密钥";
        }
        return false;
    }
    if (!(message)) {
        if (error) {
            *error = "没有输出缓冲区";
        }
        return false;
    }
    std::string plain;
    std::size_t written = 0;
    if ((!(packLoginAckPlain(ok, sessionId, &plain, error))) || (!(sealFrame(cipher, sessionKey, reinterpret_cast<const unsigned char *>(plain.data()), plain.size(), message,
                   kMaxLoginAckCipherBytes, &written, error))) || (written != kMaxLoginAckCipherBytes)) {
        wipeBytes(message, kMaxLoginAckCipherBytes);
        wipeString(&plain);
        return false;
    }
    wipeString(&plain);
    if ((ok) && (sessionId)) {
        rememberSession(sessionId);
    }
    return true;
}

}  // namespace simsession
