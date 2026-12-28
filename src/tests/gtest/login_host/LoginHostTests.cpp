/**
 * @file LoginHostTests.cpp
 * @brief 主机登录验收。只包含 HostLogin.h，只链主机库。
 *
 * 显控步骤在 test_login_display_peer 进程里。那个进程只包含 Login.h。
 */

#include "simsession/HostLogin.h"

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

TEST(AccLoginHost, KeyFilesAndSessionTable) {
    std::string error;
    const std::string dir = acctest::makeTempDir("loginhost");
    const std::string keyPath = dir + "/host_key.pem";
    const std::string pubPath = dir + "/host_pub.pem";

    std::string privatePem;
    std::string publicPem;
    ASSERT_TRUE(simsession::generateKeyPair(&privatePem, &publicPem, &error)) << error;
    ASSERT_TRUE(simsession::savePemFile(keyPath, privatePem, &error)) << error;
    ASSERT_TRUE(simsession::savePemFile(pubPath, publicPem, &error)) << error;

    std::string loadedPrivate;
    std::string loadedPublic;
    ASSERT_TRUE(simsession::loadPrivatePemFile(keyPath, &loadedPrivate, &loadedPublic, &error)) << error;
    EXPECT_EQ(loadedPublic, publicPem);

    unsigned char id[simsession::kSessionIdBytes];
    ASSERT_TRUE(simsession::makeSessionId(id, &error)) << error;
    EXPECT_FALSE(simsession::sessionExists(id));
    EXPECT_FALSE(simsession::forgetSession(id));
}

TEST(AccLoginHost, SealOpenAndSessionId) {
    std::string error;
    std::string privatePem;
    std::string publicPem;
    ASSERT_TRUE(simsession::generateKeyPair(&privatePem, &publicPem, &error)) << error;

    loginpeer::PeerProcess display;
    ASSERT_TRUE(display.start(loginpeer::siblingExe("test_login_display_peer"), &error)) << error;

    const char *userNames[2] = {"operator", "planner"};
    const char *passwords[2] = {"secret", "secret-2"};
    unsigned char sessionKeys[2][simsession::kKeyBytes];
    unsigned char sessionIds[2][simsession::kSessionIdBytes];
    unsigned char message[simsession::kLoginMessageBytes];
    std::size_t messageLen = 0;

    for (int desk = 0; desk < 2; ++desk) {
        const std::string slot = desk == 0 ? "0" : "1";
        std::string reply;
        ASSERT_TRUE(display.command("SEALLOGIN " + slot + " aes " + loginpeer::toHex(publicPem) + " " +
                                        loginpeer::toHex(userNames[desk]) + " " + loginpeer::toHex(passwords[desk]),
                                    &reply, &error))
            << error;
        std::size_t at = 0;
        const std::string sealed = okRest(reply);
        unsigned char displayKey[simsession::kKeyBytes];
        ASSERT_TRUE(loginpeer::fromHex(nextToken(sealed, &at), message, sizeof(message), &messageLen));
        ASSERT_EQ(messageLen, simsession::kLoginMessageBytes);
        ASSERT_TRUE(loginpeer::fromHex(nextToken(sealed, &at), displayKey, simsession::kKeyBytes, 0));

        std::string username;
        std::string password;
        unsigned char hostKey[simsession::kKeyBytes];
        ASSERT_TRUE(simsession::openLogin(privatePem, message, &username, &password, hostKey, &error)) << error;
        EXPECT_EQ(username, userNames[desk]);
        EXPECT_EQ(password, passwords[desk]);
        EXPECT_EQ(std::memcmp(hostKey, displayKey, simsession::kKeyBytes), 0);
        (void)std::memcpy(sessionKeys[desk], hostKey, simsession::kKeyBytes);

        ASSERT_TRUE(simsession::makeSessionId(sessionIds[desk], &error)) << error;
        EXPECT_FALSE(simsession::sessionExists(sessionIds[desk]));
        ASSERT_TRUE(simsession::sealLoginAck(sessionKeys[desk], true, sessionIds[desk], message, &error)) << error;
        EXPECT_TRUE(simsession::sessionExists(sessionIds[desk]));

        ASSERT_TRUE(display.command(
            "OPENACK " + slot + " aes " + loginpeer::toHex(message, simsession::kMaxLoginAckCipherBytes), &reply,
            &error))
            << error;
        at = 0;
        const std::string ackRest = okRest(reply);
        EXPECT_EQ(nextToken(ackRest, &at), "1");
        unsigned char gotSession[simsession::kSessionIdBytes];
        ASSERT_TRUE(loginpeer::fromHex(nextToken(ackRest, &at), gotSession, simsession::kSessionIdBytes, 0));
        EXPECT_EQ(std::memcmp(gotSession, sessionIds[desk], simsession::kSessionIdBytes), 0);

        unsigned char payload[simsession::kSealPlainBytes];
        unsigned char pingBody[5 + simsession::kSessionIdBytes];
        (void)std::memcpy(pingBody, sessionIds[desk], simsession::kSessionIdBytes);
        pingBody[simsession::kSessionIdBytes + 0] = 'p';
        pingBody[simsession::kSessionIdBytes + 1] = 'i';
        pingBody[simsession::kSessionIdBytes + 2] = 'n';
        pingBody[simsession::kSessionIdBytes + 3] = 'g';
        pingBody[simsession::kSessionIdBytes + 4] = static_cast<unsigned char>('1' + desk);
        fillBody(payload, pingBody, sizeof(pingBody));
        ASSERT_TRUE(display.command("SEAL " + slot + " aes " + loginpeer::toHex(payload, sizeof(payload)), &reply,
                                    &error))
            << error;
        ASSERT_TRUE(loginpeer::fromHex(okRest(reply), message, sizeof(message), &messageLen));
        ASSERT_EQ(messageLen, simsession::kMaxMessageBytes);
        unsigned char plain[simsession::kSealPlainBytes];
        ASSERT_TRUE(simsession::open(sessionKeys[desk], message, plain));
        EXPECT_EQ(std::memcmp(plain, payload, simsession::kSealPlainBytes), 0);
        EXPECT_TRUE(simsession::sessionExists(plain));
    }

    EXPECT_NE(std::memcmp(sessionIds[0], sessionIds[1], simsession::kSessionIdBytes), 0);
    EXPECT_NE(std::memcmp(sessionKeys[0], sessionKeys[1], simsession::kKeyBytes), 0);

    unsigned char ping[5] = {'p', 'i', 'n', 'g', '1'};
    unsigned char pingPlain[simsession::kSealPlainBytes];
    fillBody(pingPlain, ping, sizeof(ping));
    ASSERT_TRUE(simsession::seal(sessionKeys[0], pingPlain, message));
    unsigned char plain[simsession::kSealPlainBytes];
    EXPECT_FALSE(simsession::open(sessionKeys[1], message, plain));

    unsigned char other[simsession::kSessionIdBytes];
    ASSERT_TRUE(simsession::makeSessionId(other, &error)) << error;
    EXPECT_FALSE(simsession::sessionExists(other));
    unsigned char payload[simsession::kSealPlainBytes];
    unsigned char pingBody[5 + simsession::kSessionIdBytes];
    (void)std::memcpy(pingBody, sessionIds[0], simsession::kSessionIdBytes);
    (void)std::memcpy(pingBody + simsession::kSessionIdBytes, ping, 5);
    fillBody(payload, pingBody, sizeof(pingBody));
    ASSERT_TRUE(simsession::seal(sessionKeys[0], payload, message));
    ASSERT_TRUE(simsession::open(sessionKeys[0], message, plain));
    EXPECT_NE(std::memcmp(plain, other, simsession::kSessionIdBytes), 0);

    unsigned char logoutPlain[simsession::kSealPlainBytes];
    fillBody(logoutPlain, sessionIds[1], simsession::kSessionIdBytes);
    ASSERT_TRUE(simsession::seal(sessionKeys[1], logoutPlain, message));
    ASSERT_TRUE(simsession::open(sessionKeys[1], message, plain));
    EXPECT_EQ(std::memcmp(plain, sessionIds[1], simsession::kSessionIdBytes), 0);
    EXPECT_TRUE(simsession::sessionExists(sessionIds[1]));
    EXPECT_TRUE(simsession::forgetSession(sessionIds[1]));
    EXPECT_FALSE(simsession::sessionExists(sessionIds[1]));
    EXPECT_TRUE(simsession::sessionExists(sessionIds[0]));
    EXPECT_TRUE(simsession::forgetSession(sessionIds[0]));
    EXPECT_FALSE(simsession::sessionExists(sessionIds[0]));
    const unsigned char ackOk = 1;
    unsigned char ackPlain[simsession::kSealPlainBytes];
    fillBody(ackPlain, &ackOk, 1);
    ASSERT_TRUE(simsession::seal(sessionKeys[1], ackPlain, message));
    ASSERT_TRUE(simsession::open(sessionKeys[1], message, plain));
    EXPECT_EQ(plain[0], 1);
}

TEST(AccLoginHost, LoginRejected) {
    std::string error;
    std::string privatePem;
    std::string publicPem;
    ASSERT_TRUE(simsession::generateKeyPair(&privatePem, &publicPem, &error)) << error;
    loginpeer::PeerProcess display;
    ASSERT_TRUE(display.start(loginpeer::siblingExe("test_login_display_peer"), &error)) << error;
    std::string reply;
    ASSERT_TRUE(display.command("SEALLOGIN 0 aes " + loginpeer::toHex(publicPem) + " " + loginpeer::toHex("operator") +
                                    " " + loginpeer::toHex("secret"),
                                &reply, &error))
        << error;
    unsigned char message[simsession::kLoginMessageBytes];
    std::size_t messageLen = 0;
    std::size_t at = 0;
    const std::string sealed = okRest(reply);
    ASSERT_TRUE(loginpeer::fromHex(nextToken(sealed, &at), message, sizeof(message), &messageLen));
    ASSERT_EQ(messageLen, simsession::kLoginMessageBytes);
    std::string username;
    std::string password;
    unsigned char hostKey[simsession::kKeyBytes];
    ASSERT_TRUE(simsession::openLogin(privatePem, message, &username, &password, hostKey, &error)) << error;
    ASSERT_TRUE(simsession::sealLoginAck(hostKey, false, 0, message, &error)) << error;
    ASSERT_TRUE(display.command("OPENACK 0 aes " + loginpeer::toHex(message, simsession::kMaxLoginAckCipherBytes),
                                &reply, &error))
        << error;
    at = 0;
    const std::string ackRest = okRest(reply);
    EXPECT_EQ(nextToken(ackRest, &at), "0");
    unsigned char sessionId[simsession::kSessionIdBytes];
    ASSERT_TRUE(loginpeer::fromHex(nextToken(ackRest, &at), sessionId, simsession::kSessionIdBytes, 0));
    EXPECT_FALSE(simsession::sessionExists(sessionId));
}

TEST(AccLoginHost, CipherCanBeReplaced) {
    XorCipher xorCipher;
    std::string error;
    std::string privatePem;
    std::string publicPem;
    ASSERT_TRUE(simsession::generateKeyPair(&privatePem, &publicPem, &error)) << error;
    loginpeer::PeerProcess display;
    ASSERT_TRUE(display.start(loginpeer::siblingExe("test_login_display_peer"), &error)) << error;
    std::string reply;
    ASSERT_TRUE(display.command("SEALLOGIN 0 xor " + loginpeer::toHex(publicPem) + " " + loginpeer::toHex("u") + " " +
                                    loginpeer::toHex("p"),
                                &reply, &error))
        << error;
    unsigned char message[simsession::kLoginMessageBytes];
    std::size_t messageLen = 0;
    std::size_t at = 0;
    const std::string sealed = okRest(reply);
    ASSERT_TRUE(loginpeer::fromHex(nextToken(sealed, &at), message, sizeof(message), &messageLen));
    ASSERT_EQ(messageLen, simsession::kLoginMessageBytes);
    std::string username;
    std::string password;
    unsigned char hostKey[simsession::kKeyBytes];
    ASSERT_TRUE(simsession::openLogin(privatePem, message, &username, &password, hostKey, &error, &xorCipher)) << error;
    EXPECT_EQ(username, "u");
    EXPECT_EQ(password, "p");
    EXPECT_FALSE(simsession::openLogin(privatePem, message, &username, &password, hostKey, &error, 0));
}
