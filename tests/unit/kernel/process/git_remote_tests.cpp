#include <catch2/catch_test_macros.hpp>

#include "user/git_pktline.h"
#include "user/git_remote_support.h"
#include "user/http_message.h"

#include <string>
#include <string_view>

namespace Git = FeatherOS::User::Git;
namespace Http = FeatherOS::User::Http;

namespace
{

std::string Packet(std::string_view payload)
{
    std::string out;
    REQUIRE(Git::AppendPacket(&out, payload.data(), payload.size()));
    return out;
}

constexpr char Oid1[] = "1111111111111111111111111111111111111111";
constexpr char Oid2[] = "2222222222222222222222222222222222222222";

std::string Advertisement(bool service_header)
{
    std::string body;
    if (service_header)
    {
        body += Packet("# service=git-upload-pack\n");
        body += "0000";
    }
    body += Packet(std::string(Oid1) + " HEAD" + '\0' +
                   "multi_ack symref=HEAD:refs/heads/main object-format=sha1 agent=git/2\n");
    body += Packet(std::string(Oid1) + " refs/heads/main\n");
    body += Packet(std::string(Oid2) + " refs/tags/v1\n");
    body += "0000";
    return body;
}

} // namespace

TEST_CASE("pkt-lines carry a hex length that counts the header")
{
    CHECK(Packet("hi\n") == "0007hi\n");
    std::string flush;
    Git::AppendFlush(&flush);
    CHECK(flush == "0000");

    const std::string text = Packet("want x\n") + "0001" + "0000";
    const Git::Packet first = Git::ParsePacket(text.data(), text.size());
    REQUIRE(first.kind == Git::PacketKind::Data);
    CHECK(std::string_view(first.payload, first.payload_length) == "want x\n");
    CHECK(first.size == 11);
    CHECK(Git::ParsePacket(text.data() + 11, text.size() - 11).kind == Git::PacketKind::Delimiter);
    CHECK(Git::ParsePacket(text.data() + 15, text.size() - 15).kind == Git::PacketKind::Flush);
    CHECK(Git::ParsePacket("0002", 4).kind == Git::PacketKind::ResponseEnd);
}

TEST_CASE("pkt-line decoding refuses bad and cut-short packets")
{
    CHECK(Git::ParsePacket("00", 2).kind == Git::PacketKind::Incomplete);
    CHECK(Git::ParsePacket("000aab", 6).kind == Git::PacketKind::Incomplete);
    CHECK(Git::ParsePacket("zzzz", 4).kind == Git::PacketKind::Invalid);
    CHECK(Git::ParsePacket("0003", 4).kind == Git::PacketKind::Invalid);
    CHECK(Git::ParsePacket("fff1", 4).kind == Git::PacketKind::Invalid);
    CHECK(Git::ParsePacket("FFF0", 4).kind == Git::PacketKind::Incomplete);

    std::string out;
    CHECK_FALSE(Git::AppendPacket(&out, std::string(65517, 'x').data(), 65517));
    CHECK(Git::AppendPacket(&out, std::string(65516, 'x').data(), 65516));
    CHECK(out.substr(0, 4) == "fff0");
}

TEST_CASE("a URL's user and password are split off and percent-decoded")
{
    std::string stripped;
    Git::UserInfo info;
    REQUIRE(Git::SplitUserInfo("https://me:p%40ss@example.org:8443/a/b.git", &stripped, &info));
    CHECK(stripped == "https://example.org:8443/a/b.git");
    CHECK(info.user == "me");
    CHECK(info.password == "p@ss");
    CHECK(info.has_password);

    REQUIRE(Git::SplitUserInfo("https://token@example.org/r.git", &stripped, &info));
    CHECK(stripped == "https://example.org/r.git");
    CHECK(info.has_user);
    CHECK_FALSE(info.has_password);

    REQUIRE(Git::SplitUserInfo("https://example.org/a@b", &stripped, &info));
    CHECK(stripped == "https://example.org/a@b");
    CHECK_FALSE(info.has_user);

    Http::Url url{};
    REQUIRE(Git::SplitUserInfo("http://u:p@[::1]:9/x", &stripped, &info));
    REQUIRE(Http::ParseUrl(stripped.c_str(), &url) == Http::UrlStatus::Ok);
    CHECK(std::string(url.host) == "::1");
    CHECK_FALSE(Git::SplitUserInfo("not a url", &stripped, &info));
}

TEST_CASE("Basic authorization is base64 of user:password")
{
    CHECK(Git::Base64Encode("") == "");
    CHECK(Git::Base64Encode("f") == "Zg==");
    CHECK(Git::Base64Encode("fo") == "Zm8=");
    CHECK(Git::Base64Encode("foo") == "Zm9v");
    CHECK(Git::Base64Encode("foobar") == "Zm9vYmFy");
    CHECK(Git::BasicAuthorization("Aladdin", "open sesame") == "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==");
}

TEST_CASE("the credential file is searched by scheme, host, port and user")
{
    const std::string file = "# comment\n"
                             "https://a:one@example.org\n"
                             "http://a:plain@example.org\n"
                             "https://b:two@example.org:8443\n"
                             "https://c:three@example.org\r\n"
                             "garbage\n";
    Git::UserInfo info;
    REQUIRE(Git::LookupStoredCredential(file, true, "example.org", "443", &info));
    CHECK(info.user == "a");
    CHECK(info.password == "one");

    info = Git::UserInfo();
    REQUIRE(Git::LookupStoredCredential(file, false, "EXAMPLE.org", "80", &info));
    CHECK(info.password == "plain");

    info = Git::UserInfo();
    REQUIRE(Git::LookupStoredCredential(file, true, "example.org", "8443", &info));
    CHECK(info.user == "b");

    info = Git::UserInfo();
    info.user = "c";
    info.has_user = true;
    REQUIRE(Git::LookupStoredCredential(file, true, "example.org", "443", &info));
    CHECK(info.password == "three");

    info = Git::UserInfo();
    CHECK_FALSE(Git::LookupStoredCredential(file, true, "other.org", "443", &info));
}

TEST_CASE("a v0 advertisement is told from v2 and from a web page")
{
    Git::Advertisement advertisement{};
    const std::string v0 = Advertisement(true);
    REQUIRE(Git::ParseAdvertisement(v0, "git-upload-pack", &advertisement) ==
            Git::AdvertisementStatus::Ok);
    CHECK(advertisement.version == 0);
    CHECK(advertisement.body_offset == Packet("# service=git-upload-pack\n").size() + 4);

    const std::string v2 = Packet("version 2\n") + Packet("ls-refs\n") + "0000";
    REQUIRE(Git::ParseAdvertisement(v2, "git-upload-pack", &advertisement) ==
            Git::AdvertisementStatus::Ok);
    CHECK(advertisement.version == 2);
    CHECK(advertisement.body_offset == 0);

    const std::string v1 = Packet("# service=git-upload-pack\n") + "0000" + Packet("version 1\n") +
                           Packet(std::string(Oid1) + " refs/heads/main\n") + "0000";
    REQUIRE(Git::ParseAdvertisement(v1, "git-upload-pack", &advertisement) ==
            Git::AdvertisementStatus::Ok);
    CHECK(advertisement.version == 1);

    CHECK(Git::ParseAdvertisement("<html>nope</html>", "git-upload-pack", &advertisement) ==
          Git::AdvertisementStatus::NotSmart);
    CHECK(Git::ParseAdvertisement(v0, "git-receive-pack", &advertisement) ==
          Git::AdvertisementStatus::NotSmart);
    CHECK(Git::ParseAdvertisement(Packet("# service=git-upload-pack\n"), "git-upload-pack",
                                  &advertisement) == Git::AdvertisementStatus::Malformed);
}

TEST_CASE("refs of a v0 advertisement become the helper's list reply")
{
    Git::Advertisement advertisement{};
    const std::string body = Advertisement(true);
    REQUIRE(Git::ParseAdvertisement(body, "git-upload-pack", &advertisement) ==
            Git::AdvertisementStatus::Ok);
    Git::RefList list;
    REQUIRE(Git::ParseRefs(body, advertisement.body_offset, &list));
    CHECK(list.refs.size() == 3);
    CHECK(list.object_format == "sha1");
    CHECK(Git::FormatRefList(list) == std::string("@refs/heads/main HEAD\n") + Oid1 +
                                          " refs/heads/main\n" + Oid2 + " refs/tags/v1\n\n");
}

TEST_CASE("an empty repository lists nothing, and an ERR packet is reported")
{
    const std::string empty =
        Packet("0000000000000000000000000000000000000000 capabilities^{}" + std::string(1, '\0') +
               "agent=git/2\n") +
        "0000";
    Git::RefList list;
    REQUIRE(Git::ParseRefs(empty, 0, &list));
    CHECK(list.refs.empty());
    CHECK(Git::FormatRefList(list) == "\n");

    Git::RefList failed;
    CHECK_FALSE(Git::ParseRefs(Packet("ERR access denied\n"), 0, &failed));
    CHECK(failed.error == "access denied");

    Git::RefList bad;
    CHECK_FALSE(Git::ParseRefs(Packet("nothex refs/heads/x\n"), 0, &bad));
}

TEST_CASE("shallow lines are skipped and peeled tags kept")
{
    const std::string body = Packet(std::string(Oid1) + " refs/tags/v1" + '\0' + "x\n") +
                             Packet(std::string(Oid2) + " refs/tags/v1^{}\n") +
                             Packet(std::string("shallow ") + Oid1 + "\n") + "0000";
    Git::RefList list;
    REQUIRE(Git::ParseRefs(body, 0, &list));
    REQUIRE(list.refs.size() == 2);
    CHECK(list.refs[1].name == "refs/tags/v1^{}");
}

TEST_CASE("a redirected discovery URL gives the new repository path")
{
    CHECK(Git::DiscoveryPath("/r.git/", "git-upload-pack") ==
          "/r.git/info/refs?service=git-upload-pack");
    std::string base;
    REQUIRE(Git::BaseFromDiscoveryPath("/new/r.git/info/refs?service=git-upload-pack",
                                       "git-upload-pack", &base));
    CHECK(base == "/new/r.git/");
    CHECK_FALSE(Git::BaseFromDiscoveryPath("/login", "git-upload-pack", &base));
    CHECK_FALSE(Git::BaseFromDiscoveryPath("/info/refs?service=git-upload-pack",
                                           "git-receive-pack", &base));
}

TEST_CASE("http.* settings come from git config output")
{
    Git::HttpConfig config;
    Git::ParseHttpConfig("http.sslcainfo /etc/ca.pem\n"
                         "http.sslverify false\n"
                         "http.extraheader Authorization: Bearer abc\n"
                         "http.extraheader X-One: 1\n"
                         "http.proxy http://p\n",
                         &config);
    CHECK(config.ca_info == "/etc/ca.pem");
    CHECK_FALSE(config.verify);
    REQUIRE(config.extra_headers.size() == 2);
    CHECK(config.extra_headers[0] == "Authorization: Bearer abc");
    Git::ParseHttpConfig("http.extraheader\n", &config);
    CHECK(config.extra_headers.empty());
}

TEST_CASE("chunked response bodies reach the helper whole")
{
    Http::ResponseParser parser;
    std::string text = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                       "5\r\n0008x\r\n4\r\n0000\r\n0\r\n\r\n";
    std::string body;
    for (size_t offset = 0; offset < text.size(); offset += 3)
    {
        std::string piece = text.substr(offset, 3);
        const size_t count = parser.Feed(piece.data(), piece.size());
        body.append(piece.data(), count);
    }
    CHECK(parser.Done());
    CHECK(body == "0008x0000");
}
