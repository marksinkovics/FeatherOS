#include <catch2/catch_test_macros.hpp>

#include "user/apps/settings/model.h"

#include <string>

using namespace FeatherOS::SettingsApp;
namespace SP = FeatherOS::Desktop::SettingsPanes;

TEST_CASE("settings T18: an ask and a set carry their own serial and the canonical text",
          "[settings][model]")
{
    Model model;
    Outgoing ask;
    REQUIRE(model.Ask("theme.mode", 0, &ask));
    CHECK(ask.serial != 0);
    CHECK(ask.text == "theme.mode");
    Outgoing set;
    REQUIRE(model.Set("theme.family", "ember", 0, &set));
    CHECK(set.serial != ask.serial);
    CHECK(set.text == "theme.family=ember");
    Outgoing empty;
    REQUIRE(model.Set("dock.items", "", 0, &empty));
    CHECK(empty.text == "dock.items=-");
    CHECK_FALSE(model.Ask("", 0, &ask));
    CHECK_FALSE(model.Ask(std::string(65, 'a'), 0, &ask));
    CHECK_FALSE(model.Set("motion", "o\nn", 0, &ask));
}

TEST_CASE("settings T18: a confirmed value is the shell's, an empty list is `-`",
          "[settings][model]")
{
    Model model;
    Outgoing ask;
    REQUIRE(model.Ask("dock.items", 0, &ask));
    CHECK(model.StateOf("dock.items") == RowState::Pending);
    CHECK_FALSE(model.HasValue("dock.items"));
    model.Heard(ask.serial, "dock.items=-");
    CHECK(model.StateOf("dock.items") == RowState::Idle);
    CHECK(model.HasValue("dock.items"));
    CHECK(model.Value("dock.items").empty());
    model.Heard(0, "dock.items=files,notes");
    CHECK(model.Value("dock.items") == "files,notes");
    model.Heard(0, "nothing.asked=1");
    CHECK_FALSE(model.HasValue("nothing.asked"));
    model.Heard(0, "no equals sign");
    CHECK(model.PendingCount() == 0);
}

TEST_CASE("settings T18: a refused value leaves the old one and the row says so",
          "[settings][model]")
{
    Model model;
    Outgoing ask;
    REQUIRE(model.Ask("theme.family", 0, &ask));
    model.Heard(ask.serial, "theme.family=dusk");
    Outgoing set;
    REQUIRE(model.Set("theme.family", "neon", 10, &set));
    model.Heard(set.serial, "theme.family=");
    CHECK(model.StateOf("theme.family") == RowState::Refused);
    CHECK(model.Value("theme.family") == "dusk");
    CHECK(model.NextDeadline() < 0);
    // A refusal with another serial is not this ask's answer.
    REQUIRE(model.Set("theme.family", "paper", 20, &set));
    model.Heard(0, "theme.family=");
    model.Heard(set.serial + 100, "theme.family=");
    CHECK(model.StateOf("theme.family") == RowState::Pending);
    model.Heard(set.serial, "theme.family=paper");
    CHECK(model.StateOf("theme.family") == RowState::Idle);
    CHECK(model.Value("theme.family") == "paper");
}

TEST_CASE("settings T18: no answer in two seconds is Not applied, asked again after five",
          "[settings][model]")
{
    Model model;
    Outgoing set;
    REQUIRE(model.Set("motion", "off", 1000, &set));
    CHECK(model.NextDeadline() == 1000 + Model::AnswerMs);
    model.Expire(2999);
    CHECK(model.StateOf("motion") == RowState::Pending);
    model.Expire(3000);
    CHECK(model.StateOf("motion") == RowState::NotApplied);
    CHECK(model.NextDeadline() == 3000 + Model::RetryMs);
    CHECK(model.Retries(7999).empty());
    const std::vector<Outgoing> again = model.Retries(8000);
    REQUIRE(again.size() == 1);
    CHECK(again[0].text == "motion=off");
    CHECK(again[0].serial != set.serial);
    CHECK(model.StateOf("motion") == RowState::Pending);
    model.Expire(10000);
    CHECK(model.Retries(15000).size() == 1);
    model.Expire(17000);
    CHECK(model.Retries(30000).empty());
    CHECK(model.StateOf("motion") == RowState::NotApplied);
    CHECK(model.NextDeadline() < 0);
}

TEST_CASE("settings T18: a late answer with serial 0 clears Not applied", "[settings][model]")
{
    Model model;
    Outgoing set;
    REQUIRE(model.Set("motion", "off", 0, &set));
    model.Expire(Model::AnswerMs);
    REQUIRE(model.StateOf("motion") == RowState::NotApplied);
    model.Heard(0, "motion=on");
    CHECK(model.StateOf("motion") == RowState::NotApplied);
    CHECK(model.Value("motion") == "on");
    model.Heard(0, "motion=off");
    CHECK(model.StateOf("motion") == RowState::Idle);
    CHECK(model.Value("motion") == "off");
}

TEST_CASE("settings T18: at most eight asks wait at once", "[settings][model]")
{
    Model model;
    Outgoing ask;
    for (int index = 0; index < 8; ++index)
    {
        REQUIRE(model.Ask("key" + std::to_string(index), 0, &ask));
    }
    CHECK_FALSE(model.Ask("key8", 0, &ask));
    CHECK_FALSE(model.HasValue("key8"));
    // A key already waiting may be asked again.
    CHECK(model.Set("key3", "x", 0, &ask));
    CHECK(model.PendingCount() == 8);
    model.Heard(ask.serial, "key3=x");
    CHECK(model.Ask("key8", 0, &ask));
}

TEST_CASE("settings T18: availability is the row's sentence, or a key the shell does not know",
          "[settings][model]")
{
    Model model;
    const SP::Pane* appearance = SP::FindPane("appearance");
    REQUIRE(appearance != nullptr);
    const SP::Row& row = appearance->rows[0];
    CHECK(model.DisabledReason(row).empty());
    SP::Row disabled = row;
    disabled.disabled = "Not available yet";
    CHECK(model.DisabledReason(disabled) == "Not available yet");
    Outgoing ask;
    REQUIRE(model.Ask(row.key, 0, &ask));
    model.Heard(ask.serial, std::string(row.key) + "=");
    CHECK(model.DisabledReason(row) == SP::NotAvailableYet);
    REQUIRE(model.Ask(row.key, 1, &ask));
    model.Heard(ask.serial, std::string(row.key) + "=dusk");
    CHECK(model.DisabledReason(row).empty());
}
