/**
 * @file LoginTests.cpp
 * @brief 显控登录验收。只包含 Login.h，只链显控库。
 *
 * 主机步骤在 test_login_host_peer 进程里。那个进程只包含 HostLogin.h。
 */

#include "simsession/Login.h"

#include "LoginPeer.h"
#include "TestFs.h"

#include <cstring>
#include <string>

#include <gtest/gtest.h>

namespace {

class XorCipher : public simsession::Cipher {
public:
    virtual ~XorCipher(void) {}
    virtual const char *name(void) const override { return "XOR"; }
    virtual bool encrypt(const unsigned char key[simsession::kKeyBytes], const unsigned char iv[simsession::kIvBytes],
                 const unsigned char *aad, std::size_t aadLen, const unsigned char *plain, std::size_t plainLen,
                 unsigned char *out, std::size_t outCap, std::size_t *outLen, std::string *error) override {
        (void)key;
        (void)iv;
        if ((!(out)) || (!(outLen)) || ((plainLen > 0) && (!(plain)))) {
            if (error) {
                *error = "没有输出缓冲区";
            }
            return false;
        }
        if (outCap < plainLen + simsession::kTagBytes) {
            if (error) {
                *error = "缓冲区不够";
            }
            return false;
        }
        for (std::size_t i = 0; i < plainLen; ++i) {
            out[i] = static_cast<unsigned char>((plain[i]) ^ (0x5A));
        }
        out[plainLen] = static_cast<unsigned char>((aadLen) & (0xFF));
        for (std::size_t i = 1; i < simsession::kTagBytes; ++i) {
            out[plainLen + i] = 0xA5;
        }
        *outLen = plainLen + simsession::kTagBytes;
        (void)aad;
        return true;
    }

    virtual bool decrypt(const unsigned char key[simsession::kKeyBytes], const unsigned char iv[simsession::kIvBytes],
                 const unsigned char *aad, std::size_t aadLen, const unsigned char *in, std::size_t inLen,
                 unsigned char *plain, std::size_t plainCap, std::size_t *plainLen, std::string *error) override {
        (void)key;
        (void)iv;
        (void)aad;
        if ((!(plainLen)) || (!(in)) || (inLen < simsession::kTagBytes) || (in[inLen - simsession::kTagBytes] != static_cast<unsigned char>((aadLen) & (0xFF)))) {
            if (error) {
                *error = "解密失败";
            }
            return false;
        }
        for (std::size_t i = 1; i < simsession::kTagBytes; ++i) {
            if (in[inLen - simsession::kTagBytes + i] != 0xA5) {
                if (error) {
                    *error = "解密失败";
                }
                return false;
            }
        }
        const std::size_t n = inLen - simsession::kTagBytes;
        if ((n > plainCap) || ((n > 0) && (!(plain)))) {
            if (error) {
                *error = "缓冲区不够";
            }
            return false;
        }
        for (std::size_t i = 0; i < n; ++i) {
            plain[i] = static_cast<unsigned char>((in[i]) ^ (0x5A));
        }
        *plainLen = n;
        return true;
    }
};

std::string nextToken(const std::string &line, std::size_t *at) {
    while ((*at < line.size()) && (line[*at] == ' ')) {
        ++*at;
    }
    const std::size_t begin = *at;
    while ((*at < line.size()) && (line[*at] != ' ')) {
        ++*at;
    }
    return line.substr(begin, *at - begin);
}

std::string okRest(const std::string &reply) { return reply.size() > 3 ? reply.substr(3) : std::string(); }

void fillBody(unsigned char out[simsession::kSealPlainBytes], const void *data, std::size_t n) {
    (void)std::memset(out, 0, simsession::kSealPlainBytes);
    if ((data) && (n > 0) && (n <= simsession::kSealPlainBytes)) {
        (void)std::memcpy(out, data, n);
    }
}

}  // namespace

TEST(AccLogin, SealOpenAndSessionId) {
    std::string error;
    const std::string dir = acctest::makeTempDir("login");
    loginpeer::PeerProcess host;
    ASSERT_TRUE(host.start(loginpeer::siblingExe("test_login_host_peer"), &error)) << error;
    std::string reply;
    ASSERT_TRUE(host.command("KEYS " + loginpeer::toHex(dir), &reply, &error)) << error;
    std::string publicPem;
    ASSERT_TRUE(loginpeer::fromHex(okRest(reply), &publicPem));
    ASSERT_FALSE(publicPem.empty());

    const char *userNames[2] = {"operator", "planner"};
    const char *passwords[2] = {"secret", "secret-2"};
    unsigned char sessionKeys[2][simsession::kKeyBytes];
    unsigned char sessionIds[2][simsession::kSessionIdBytes];
    unsigned char message[simsession::kLoginMessageBytes];
    std::size_t messageLen = 0;

    for (int desk = 0; desk < 2; ++desk) {
        ASSERT_TRUE(simsession::sealLogin(publicPem, userNames[desk], passwords[desk], message, sessionKeys[desk],
                                           &error))
            << error;

        const std::string slot = desk == 0 ? "0" : "1";
        ASSERT_TRUE(host.command("LOGIN aes " + loginpeer::toHex(message, simsession::kLoginMessageBytes) + " " + slot,
                                 &reply, &error))
            << error;
        std::size_t at = 0;
        const std::string loginRest = okRest(reply);
        std::string username;
        std::string password;
        unsigned char hostKey[simsession::kKeyBytes];
        ASSERT_TRUE(loginpeer::fromHex(nextToken(loginRest, &at), &username));
        ASSERT_TRUE(loginpeer::fromHex(nextToken(loginRest, &at), &password));
        ASSERT_TRUE(loginpeer::fromHex(nextToken(loginRest, &at), hostKey, simsession::kKeyBytes, 0));
        EXPECT_EQ(username, userNames[desk]);
        EXPECT_EQ(password, passwords[desk]);
        EXPECT_EQ(std::memcmp(hostKey, sessionKeys[desk], simsession::kKeyBytes), 0);

        ASSERT_TRUE(host.command("ACK " + slot + " 1 aes", &reply, &error)) << error;
        at = 0;
        const std::string ackRest = okRest(reply);
        ASSERT_TRUE(loginpeer::fromHex(nextToken(ackRest, &at), message, sizeof(message), &messageLen));
        ASSERT_TRUE(loginpeer::fromHex(nextToken(ackRest, &at), sessionIds[desk], simsession::kSessionIdBytes, 0));
        EXPECT_EQ(messageLen, simsession::kMaxLoginAckCipherBytes);
        EXPECT_FALSE(simsession::sessionExists(sessionIds[desk]));

        bool ok = false;
        unsigned char gotSession[simsession::kSessionIdBytes];
        ASSERT_TRUE(simsession::openLoginAck(sessionKeys[desk], message, &ok, gotSession, &error)) << error;
        EXPECT_TRUE(ok);
        EXPECT_EQ(std::memcmp(gotSession, sessionIds[desk], simsession::kSessionIdBytes), 0);
        EXPECT_TRUE(simsession::sessionExists(gotSession));

        unsigned char payload[simsession::kSealPlainBytes];
        unsigned char pingBody[5 + simsession::kSessionIdBytes];
        (void)std::memcpy(pingBody, sessionIds[desk], simsession::kSessionIdBytes);
        pingBody[simsession::kSessionIdBytes + 0] = 'p';
        pingBody[simsession::kSessionIdBytes + 1] = 'i';
        pingBody[simsession::kSessionIdBytes + 2] = 'n';
        pingBody[simsession::kSessionIdBytes + 3] = 'g';
        pingBody[simsession::kSessionIdBytes + 4] = static_cast<unsigned char>('1' + desk);
        fillBody(payload, pingBody, sizeof(pingBody));
        ASSERT_TRUE(simsession::seal(sessionKeys[desk], payload, message));
        ASSERT_TRUE(host.command("OPEN " + slot + " aes " + loginpeer::toHex(message, simsession::kMaxMessageBytes),
                                 &reply, &error))
            << error;
        unsigned char plain[simsession::kSealPlainBytes];
        std::size_t plainLen = 0;
        ASSERT_TRUE(loginpeer::fromHex(okRest(reply), plain, sizeof(plain), &plainLen));
        ASSERT_EQ(plainLen, simsession::kSealPlainBytes);
        EXPECT_EQ(std::memcmp(plain, payload, simsession::kSealPlainBytes), 0);
        EXPECT_EQ(std::memcmp(plain, sessionIds[desk], simsession::kSessionIdBytes), 0);
    }

    EXPECT_NE(std::memcmp(sessionIds[0], sessionIds[1], simsession::kSessionIdBytes), 0);
    EXPECT_NE(std::memcmp(sessionKeys[0], sessionKeys[1], simsession::kKeyBytes), 0);

    unsigned char ping[5] = {'p', 'i', 'n', 'g', '1'};
    unsigned char pingPlain[simsession::kSealPlainBytes];
    fillBody(pingPlain, ping, sizeof(ping));
    ASSERT_TRUE(simsession::seal(sessionKeys[0], pingPlain, message));
    unsigned char plain[simsession::kSealPlainBytes];
    std::size_t plainLen = 0;
    EXPECT_FALSE(simsession::open(sessionKeys[1], message, plain));

    unsigned char payload[simsession::kSealPlainBytes];
    unsigned char pingBody[5 + simsession::kSessionIdBytes];
    (void)std::memcpy(pingBody, sessionIds[0], simsession::kSessionIdBytes);
    (void)std::memcpy(pingBody + simsession::kSessionIdBytes, ping, 5);
    fillBody(payload, pingBody, sizeof(pingBody));
    ASSERT_TRUE(simsession::seal(sessionKeys[0], payload, message));
    ASSERT_TRUE(simsession::open(sessionKeys[0], message, plain));
    EXPECT_EQ(std::memcmp(plain, sessionIds[0], simsession::kSessionIdBytes), 0);

    unsigned char logoutPlain[simsession::kSealPlainBytes];
    fillBody(logoutPlain, sessionIds[1], simsession::kSessionIdBytes);
    ASSERT_TRUE(simsession::seal(sessionKeys[1], logoutPlain, message));
    ASSERT_TRUE(host.command("OPEN 1 aes " + loginpeer::toHex(message, simsession::kMaxMessageBytes), &reply, &error))
        << error;
    ASSERT_TRUE(loginpeer::fromHex(okRest(reply), plain, sizeof(plain), &plainLen));
    ASSERT_EQ(plainLen, simsession::kSealPlainBytes);
    EXPECT_EQ(std::memcmp(plain, sessionIds[1], simsession::kSessionIdBytes), 0);
    ASSERT_TRUE(host.command("EXISTS " + loginpeer::toHex(sessionIds[1], simsession::kSessionIdBytes), &reply, &error))
        << error;
    EXPECT_EQ(okRest(reply), "1");
    ASSERT_TRUE(host.command("FORGET " + loginpeer::toHex(sessionIds[1], simsession::kSessionIdBytes), &reply, &error))
        << error;
    EXPECT_EQ(okRest(reply), "1");
    ASSERT_TRUE(host.command("EXISTS " + loginpeer::toHex(sessionIds[1], simsession::kSessionIdBytes), &reply, &error))
        << error;
    EXPECT_EQ(okRest(reply), "0");
    ASSERT_TRUE(host.command("EXISTS " + loginpeer::toHex(sessionIds[0], simsession::kSessionIdBytes), &reply, &error))
        << error;
    EXPECT_EQ(okRest(reply), "1");
    ASSERT_TRUE(host.command("FORGET " + loginpeer::toHex(sessionIds[0], simsession::kSessionIdBytes), &reply, &error))
        << error;
    EXPECT_TRUE(simsession::forgetSession(sessionIds[1]));
    EXPECT_FALSE(simsession::sessionExists(sessionIds[1]));
    EXPECT_TRUE(simsession::sessionExists(sessionIds[0]));
    EXPECT_TRUE(simsession::forgetSession(sessionIds[0]));
    EXPECT_FALSE(simsession::sessionExists(sessionIds[0]));

    const unsigned char ackOk = 1;
    unsigned char ackPlain[simsession::kSealPlainBytes];
    fillBody(ackPlain, &ackOk, 1);
    ASSERT_TRUE(host.command("SEAL 1 aes " + loginpeer::toHex(ackPlain, simsession::kSealPlainBytes), &reply, &error))
        << error;
    ASSERT_TRUE(loginpeer::fromHex(okRest(reply), message, sizeof(message), &messageLen));
    ASSERT_EQ(messageLen, simsession::kMaxMessageBytes);
    ASSERT_TRUE(simsession::open(sessionKeys[1], message, plain));
    EXPECT_EQ(plain[0], 1);
}

TEST(AccLogin, LoginRejected) {
    std::string error;
    loginpeer::PeerProcess host;
    ASSERT_TRUE(host.start(loginpeer::siblingExe("test_login_host_peer"), &error)) << error;
    std::string reply;
    ASSERT_TRUE(host.command("MAKEKEYS", &reply, &error)) << error;
    std::string publicPem;
    ASSERT_TRUE(loginpeer::fromHex(okRest(reply), &publicPem));

    unsigned char message[simsession::kLoginMessageBytes];
    std::size_t messageLen = 0;
    unsigned char displayKey[simsession::kKeyBytes];
    ASSERT_TRUE(simsession::sealLogin(publicPem, "operator", "secret", message, displayKey, &error)) << error;
    ASSERT_TRUE(host.command("LOGIN aes " + loginpeer::toHex(message, simsession::kLoginMessageBytes) + " 0", &reply,
                             &error))
        << error;
    ASSERT_TRUE(host.command("ACK 0 0 aes", &reply, &error)) << error;
    std::size_t at = 0;
    ASSERT_TRUE(loginpeer::fromHex(nextToken(okRest(reply), &at), message, sizeof(message), &messageLen));
    ASSERT_EQ(messageLen, simsession::kMaxLoginAckCipherBytes);
    bool ok = true;
    unsigned char sessionId[simsession::kSessionIdBytes];
    ASSERT_TRUE(simsession::openLoginAck(displayKey, message, &ok, sessionId, &error)) << error;
    EXPECT_FALSE(ok);
    EXPECT_FALSE(simsession::sessionExists(sessionId));
}

TEST(AccLogin, CipherCanBeReplaced) {
    XorCipher xorCipher;
    std::string error;
    loginpeer::PeerProcess host;
    ASSERT_TRUE(host.start(loginpeer::siblingExe("test_login_host_peer"), &error)) << error;
    std::string reply;
    ASSERT_TRUE(host.command("MAKEKEYS", &reply, &error)) << error;
    std::string publicPem;
    ASSERT_TRUE(loginpeer::fromHex(okRest(reply), &publicPem));

    unsigned char message[simsession::kLoginMessageBytes];
    unsigned char displayKey[simsession::kKeyBytes];
    ASSERT_TRUE(simsession::sealLogin(publicPem, "u", "p", message, displayKey, &error, &xorCipher)) << error;
    ASSERT_TRUE(host.command("LOGIN xor " + loginpeer::toHex(message, simsession::kLoginMessageBytes) + " 0", &reply,
                             &error))
        << error;
    std::size_t at = 0;
    const std::string rest = okRest(reply);
    std::string username;
    std::string password;
    ASSERT_TRUE(loginpeer::fromHex(nextToken(rest, &at), &username));
    ASSERT_TRUE(loginpeer::fromHex(nextToken(rest, &at), &password));
    EXPECT_EQ(username, "u");
    EXPECT_EQ(password, "p");
    ASSERT_TRUE(host.command("LOGIN aes " + loginpeer::toHex(message, simsession::kLoginMessageBytes) + " 0", &reply,
                             &error) == false);
}
