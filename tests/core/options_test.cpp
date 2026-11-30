// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/options.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/error.h"
#include "support/optional_value.h"

using Catch::Approx;
using coney::ErrorCode;
using coney::parseOptions;

namespace {
// Parses a fixed list of arguments, sparing each test the span conversion.
template <std::size_t N> auto parse(const std::array<std::string_view, N>& args) {
    return parseOptions(std::span<const std::string_view>(args));
}
} // namespace

// No test name starts with "-": ctest runs each case as `coney_tests "<name>"`, and Catch2 would read a leading "--"
// as one of its own options (a case named "--help ..." would print Catch2's help and pass without running).

TEST_CASE("no arguments runs until the window closes", "[options]") {
    auto result = parseOptions({});
    REQUIRE(result.has_value());
    CHECK_FALSE(result->frameLimit.has_value());
    CHECK_FALSE(result->showHelp);
}

TEST_CASE("giving --frames N sets the frame limit", "[options]") {
    auto result = parse(std::array<std::string_view, 2>{"--frames", "3"});
    REQUIRE(result.has_value());
    CHECK(result->frameLimit == 3);
}

TEST_CASE("giving --frames the largest allowed value is accepted", "[options]") {
    auto result = parse(std::array<std::string_view, 2>{"--frames", "1000000"});
    REQUIRE(result.has_value());
    CHECK(result->frameLimit == coney::kMaxFrameLimit);
}

TEST_CASE("giving --help is recognised", "[options]") {
    auto result = parse(std::array<std::string_view, 1>{"--help"});
    REQUIRE(result.has_value());
    CHECK(result->showHelp);
}

TEST_CASE("giving --frames without a value is an error naming --frames", "[options]") {
    auto result = parse(std::array<std::string_view, 1>{"--frames"});
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().code == ErrorCode::InvalidArgument);
    CHECK(result.error().message.find("--frames") != std::string::npos);
}

TEST_CASE("giving --frames a value that is not a positive whole number in range is an error", "[options]") {
    for (std::string_view bad : {"abc", "0", "-3", "3x", "", "1000001", "99999999999", " 3"}) {
        CAPTURE(bad);
        auto result = parse(std::array<std::string_view, 2>{"--frames", bad});
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ErrorCode::InvalidArgument);
        CHECK(result.error().message.find("--frames") != std::string::npos);
    }
}

TEST_CASE("an unknown option is an error naming it", "[options]") {
    auto result = parse(std::array<std::string_view, 1>{"--fullscreen"});
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().message.find("--fullscreen") != std::string::npos);
}

TEST_CASE("a stray positional argument is an error naming it", "[options]") {
    auto result = parse(std::array<std::string_view, 1>{"game.iso"});
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().message.find("game.iso") != std::string::npos);
}

TEST_CASE("giving --frames twice is an error", "[options]") {
    auto result = parse(std::array<std::string_view, 4>{"--frames", "3", "--frames", "4"});
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().message.find("--frames") != std::string::npos);
}

TEST_CASE("the usage text documents every option", "[options]") {
    CHECK(coney::usageText().find("--frames") != std::string_view::npos);
    CHECK(coney::usageText().find("--help") != std::string_view::npos);
}

TEST_CASE("giving --disc and --load collects the disc and the entries in order", "[options]") {
    auto result = parse(std::array<std::string_view, 6>{"--disc", "H:\\", "--load", "level1.lev", "--load", "0x1"});
    REQUIRE(result.has_value());
    CHECK(result->discPath == "H:\\");
    CHECK(result->loads == std::vector<std::string>{"level1.lev", "0x1"});
}

TEST_CASE("giving --load without --disc is an error naming --disc", "[options]") {
    auto result = parse(std::array<std::string_view, 2>{"--load", "level1.lev"});
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().message.find("--disc") != std::string::npos);
}

TEST_CASE("giving --disc or --load without a value is an error", "[options]") {
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--disc"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--load"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--disc", "y"}).has_value());
}

TEST_CASE("the usage text documents the disc options", "[options]") {
    CHECK(coney::usageText().find("--disc") != std::string_view::npos);
    CHECK(coney::usageText().find("--load") != std::string_view::npos);
}

TEST_CASE("giving --headless, --view-txd and --screenshot sets them", "[options]") {
    auto viewer = parse(std::array<std::string_view, 8>{"--disc", "H:\\", "--view-txd", "0x1234", "--frames", "3",
                                                        "--screenshot", "out.png"});
    REQUIRE(viewer.has_value());
    CHECK(viewer->viewTxd == "0x1234");
    CHECK(viewer->screenshotPath == "out.png");
    CHECK_FALSE(viewer->headless);
    auto headless = parse(std::array<std::string_view, 3>{"--headless", "--frames", "1"});
    REQUIRE(headless.has_value());
    CHECK(headless->headless);
}

TEST_CASE("the viewer and screenshot options refuse what cannot work", "[options]") {
    // --view-txd needs --disc and a value, once, and does not go with --load.
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--view-txd", "a"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--view-txd"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--view-txd", "a", "--view-txd", "b"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--view-txd", "a", "--load", "b"}).has_value());
    // --screenshot needs --frames and a window.
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--screenshot", "a.png"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 5>{"--screenshot", "a.png", "--frames", "1", "--headless"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--screenshot"}).has_value());
}

TEST_CASE("--help wins over options that do not go together", "[options]") {
    auto result = parse(std::array<std::string_view, 3>{"--view-txd", "a", "--help"});
    REQUIRE(result.has_value());
    CHECK(result->showHelp);
}

TEST_CASE("the usage text documents the viewer options", "[options]") {
    CHECK(coney::usageText().find("--view-txd") != std::string_view::npos);
    CHECK(coney::usageText().find("--screenshot") != std::string_view::npos);
    CHECK(coney::usageText().find("--headless") != std::string_view::npos);
}

TEST_CASE("the sheet viewer option takes a sheet and needs a disc and no other viewer", "[options]") {
    auto viewer = parse(std::array<std::string_view, 4>{"--disc", "H:\\", "--view-sheet", "menu_system"});
    REQUIRE(viewer.has_value());
    CHECK(viewer->viewSheet == "menu_system");
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--view-sheet", "a"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--view-sheet"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--view-sheet", "a", "--view-txd", "b"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--view-sheet", "a", "--load", "b"}).has_value());
    CHECK(coney::usageText().find("--view-sheet") != std::string_view::npos);
}

TEST_CASE("the world viewer option takes a name and needs a disc and no other viewer", "[options]") {
    auto viewer = parse(std::array<std::string_view, 4>{"--disc", "H:\\", "--view-world", "level2"});
    REQUIRE(viewer.has_value());
    CHECK(viewer->viewWorld == "level2");
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--view-world", "level2"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--view-world"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--view-world", "a", "--view-sheet", "b"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--view-world", "a", "--load", "b"}).has_value());
    CHECK(coney::usageText().find("--view-world") != std::string_view::npos);
}

TEST_CASE("the play option takes a level and needs a disc and no viewer", "[options]") {
    auto play = parse(std::array<std::string_view, 4>{"--disc", "H:\\", "--play-level", "level99"});
    REQUIRE(play.has_value());
    CHECK(play->playLevel == "level99");
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--play-level", "level99"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--play-level"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "a", "--view-world", "b"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "a", "--view-character"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "a", "--render-references", "o"})
                    .has_value());
    CHECK(coney::usageText().find("--play-level") != std::string_view::npos);
}

TEST_CASE("the input script option takes a file and may be given once", "[options]") {
    auto scripted = parse(std::array<std::string_view, 3>{"--input-script", "menu.txt", "--headless"});
    REQUIRE(scripted.has_value());
    CHECK(scripted->inputScript == "menu.txt");
    CHECK(scripted->headless);
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--input-script"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--input-script", "a", "--input-script", "b"}).has_value());
    CHECK(coney::usageText().find("--input-script FILE") != std::string_view::npos);
}

TEST_CASE("the record-input option takes a file, may be given once and is a developer's option", "[options]") {
    // Expected: Coney's own debug option (docs/guides/run-log.md#input-recording), no counterpart in the original.
    auto recorded = parse(std::array<std::string_view, 3>{"--record-input", "run.input.txt", "--headless"});
    REQUIRE(recorded.has_value());
    CHECK(recorded->recordInput == "run.input.txt");
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--record-input"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--record-input", "a", "--record-input", "b"}).has_value());
    // It does not put a run in test mode: a person's run records beside its log too.
    auto alone = parse(std::array<std::string_view, 2>{"--record-input", "a"});
    REQUIRE(alone.has_value());
    CHECK_FALSE(coney::isTestMode(*alone));
    // The release build's player options refuse it.
    const std::array<std::string_view, 2> release{"--record-input", "a"};
    CHECK_FALSE(parseOptions(std::span<const std::string_view>(release), coney::OptionSet::Player).has_value());
    CHECK(coney::usageText().find("--record-input FILE") != std::string_view::npos);
}

TEST_CASE("the text viewer option takes a font and a text and needs a disc", "[options]") {
    auto viewer = parse(std::array<std::string_view, 5>{"--disc", "H:\\", "--view-text", "big_font", "@0x1f"});
    REQUIRE(viewer.has_value());
    if (!viewer) {
        return;
    }
    // A local copy: clang-tidy cannot follow a check through the outer optional.
    const std::optional<coney::TextView> view = viewer->viewText;
    REQUIRE(view.has_value());
    if (!view) {
        return;
    }
    CHECK(view->font == "big_font");
    CHECK(view->text == "@0x1f");
    CHECK(viewer->language == coney::Language::English);
    CHECK(!parse(std::array<std::string_view, 3>{"--view-text", "big_font", "a"}).has_value());
    CHECK(!parse(std::array<std::string_view, 4>{"--disc", "x", "--view-text", "big_font"}).has_value());
    CHECK(!parse(std::array<std::string_view, 7>{"--disc", "x", "--view-text", "f", "a", "--view-sheet", "b"})
               .has_value());
    CHECK(coney::usageText().find("--view-text FONT TEXT") != std::string_view::npos);
}

TEST_CASE("the language option takes one of the five codes", "[options]") {
    auto german = parse(std::array<std::string_view, 2>{"--language", "de"});
    REQUIRE(german.has_value());
    CHECK(german->language == coney::Language::German);
    CHECK(!parse(std::array<std::string_view, 2>{"--language", "jp"}).has_value());
    CHECK(!parse(std::array<std::string_view, 1>{"--language"}).has_value());
    CHECK(!parse(std::array<std::string_view, 4>{"--language", "en", "--language", "fr"}).has_value());
}

TEST_CASE("the character viewer takes a name or defaults to Rembrandt, and a clip with the anim option", "[options]") {
    auto named =
        parse(std::array<std::string_view, 6>{"--disc", "x", "--view-character", "warr_ty_cv", "--anim", "408"});
    REQUIRE(named.has_value());
    CHECK(named->viewCharacter.value_or("") == "warr_ty_cv");
    CHECK(named->animClip.value_or("") == "408");
    // Without a name, or with another option next, the default.
    auto bare = parse(std::array<std::string_view, 5>{"--disc", "x", "--view-character", "--frames", "3"});
    REQUIRE(bare.has_value());
    CHECK(bare->viewCharacter.value_or("") == coney::kDefaultViewCharacter);
    CHECK(bare->frameLimit == 3);
    CHECK(!parse(std::array<std::string_view, 1>{"--view-character"}).has_value());
    CHECK(!parse(std::array<std::string_view, 4>{"--disc", "x", "--anim", "walk"}).has_value());
    CHECK(!parse(std::array<std::string_view, 5>{"--disc", "x", "--view-character", "--view-world", "level2"})
               .has_value());
    CHECK(coney::usageText().find("--view-character [NAME]") != std::string_view::npos);
}

TEST_CASE("the reference renderer takes a folder, characters to render and a name list, and needs a disc",
          "[options]") {
    auto all = parse(std::array<std::string_view, 4>{"--disc", "x", "--render-references", "out"});
    REQUIRE(all.has_value());
    CHECK(all->renderReferences.value_or("") == "out");
    CHECK(all->only.empty());
    CHECK_FALSE(all->namesFile.has_value());
    auto some = parse(std::array<std::string_view, 10>{"--disc", "x", "--render-references", "out", "--only",
                                                       "warr_re_cv", "--only", "0x1234abcd", "--names", "names.txt"});
    REQUIRE(some.has_value());
    CHECK(some->only == std::vector<std::string>{"warr_re_cv", "0x1234abcd"});
    CHECK(some->namesFile.value_or("") == "names.txt");

    CHECK(!parse(std::array<std::string_view, 2>{"--render-references", "out"}).has_value());
    CHECK(!parse(std::array<std::string_view, 2>{"--only", "warr_re_cv"}).has_value());
    CHECK(
        !parse(std::array<std::string_view, 5>{"--disc", "x", "--render-references", "out", "--headless"}).has_value());
    CHECK(!parse(std::array<std::string_view, 6>{"--disc", "x", "--render-references", "out", "--frames", "3"})
               .has_value());
    CHECK(!parse(std::array<std::string_view, 5>{"--disc", "x", "--render-references", "out", "--view-character"})
               .has_value());
    CHECK(coney::usageText().find("--render-references DIR") != std::string_view::npos);
}

TEST_CASE("the reference renderer's --kind picks one list or all, once", "[options]") {
    auto unset = parse(std::array<std::string_view, 4>{"--disc", "x", "--render-references", "out"});
    REQUIRE(unset.has_value());
    CHECK_FALSE(unset->referenceKind.has_value());
    for (const auto& [text, kind] :
         {std::pair{"all", coney::ReferenceKind::All}, std::pair{"characters", coney::ReferenceKind::Characters},
          std::pair{"objects", coney::ReferenceKind::Objects}, std::pair{"cars", coney::ReferenceKind::Cars},
          std::pair{"radar", coney::ReferenceKind::Radar}, std::pair{"particles", coney::ReferenceKind::Particles}}) {
        auto picked =
            parse(std::array<std::string_view, 6>{"--disc", "x", "--render-references", "out", "--kind", text});
        REQUIRE(picked.has_value());
        CHECK(picked->referenceKind == kind);
    }
    CHECK(!parse(std::array<std::string_view, 6>{"--disc", "x", "--render-references", "out", "--kind", "props"})
               .has_value());
    CHECK(!parse(std::array<std::string_view, 5>{"--disc", "x", "--render-references", "out", "--kind"}).has_value());
    CHECK(!parse(std::array<std::string_view, 8>{"--disc", "x", "--render-references", "out", "--kind", "objects",
                                                 "--kind", "objects"})
               .has_value());
    CHECK(!parse(std::array<std::string_view, 4>{"--disc", "x", "--kind", "objects"}).has_value());
    CHECK(coney::usageText().find("--kind KIND") != std::string_view::npos);
}

TEST_CASE("the frame pacing options default to no cap with vsync on, outside test mode", "[options]") {
    auto plain = parseOptions({});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->fpsCap.has_value());
    CHECK(plain->vsync);
    CHECK_FALSE(plain->lineBlend);
    CHECK_FALSE(plain->showFps);
    CHECK_FALSE(coney::isTestMode(*plain));

    auto paced = parse(std::array<std::string_view, 5>{"--fps-cap", "144", "--vsync", "off", "--show-fps"});
    REQUIRE(paced.has_value());
    CHECK(paced->fpsCap == 144);
    CHECK_FALSE(paced->vsync);
    CHECK(paced->showFps);
    auto uncapped = parse(std::array<std::string_view, 2>{"--fps-cap", "0"});
    REQUIRE(uncapped.has_value());
    CHECK(uncapped->fpsCap == 0);
}

TEST_CASE("the frame pacing options refuse bad values and test mode", "[options]") {
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--fps-cap", "-1"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--fps-cap", "1001"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--fps-cap", "60fps"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--fps-cap"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--vsync", "maybe"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--vsync", "on", "--vsync", "off"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--line-blend", "half"}).has_value());
    auto sharp = parse(std::array<std::string_view, 2>{"--line-blend", "off"});
    REQUIRE(sharp.has_value());
    CHECK_FALSE(sharp->lineBlend);
    auto soft = parse(std::array<std::string_view, 2>{"--line-blend", "on"});
    REQUIRE(soft.has_value());
    CHECK(soft->lineBlend);
    // Test mode is lockstep with no clock: a cap or a rate report means nothing there.
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--fps-cap", "60", "--frames", "3"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--show-fps", "--headless"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--vsync", "off", "--headless"}).has_value());
    auto script = parse(std::array<std::string_view, 2>{"--input-script", "a.txt"});
    REQUIRE(script.has_value());
    CHECK(coney::isTestMode(*script));
    CHECK(coney::usageText().find("--fps-cap") != std::string_view::npos);
}

TEST_CASE("the window takes the focus only in a run a person plays", "[options]") {
    auto plain = parseOptions({});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->noActivate);
    CHECK(coney::activatesWindow(*plain));

    auto asked = parse(std::array<std::string_view, 1>{"--no-activate"});
    REQUIRE(asked.has_value());
    CHECK(asked->noActivate);
    CHECK_FALSE(coney::activatesWindow(*asked));

    // Agents and tools start Coney in test mode, so their windows never take the focus, flag or not.
    auto scripted = parse(std::array<std::string_view, 2>{"--frames", "30"});
    REQUIRE(scripted.has_value());
    CHECK_FALSE(coney::activatesWindow(*scripted));
    auto shot = parse(std::array<std::string_view, 4>{"--frames", "1", "--screenshot", "a.png"});
    REQUIRE(shot.has_value());
    CHECK_FALSE(coney::activatesWindow(*shot));
    auto references = parse(std::array<std::string_view, 4>{"--disc", "x", "--render-references", "out"});
    REQUIRE(references.has_value());
    CHECK_FALSE(coney::activatesWindow(*references));
    CHECK(coney::usageText().find("--no-activate") != std::string_view::npos);
}

TEST_CASE("window-display names the display the window opens on", "[options]") {
    auto plain = parseOptions({});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->windowDisplay.has_value());

    auto asked = parse(std::array<std::string_view, 2>{"--window-display", "portrait"});
    REQUIRE(asked.has_value());
    CHECK(asked->windowDisplay == "portrait");
    // Any text is taken as given: whether a display matches is known only once the window system lists them.
    auto name = parse(std::array<std::string_view, 2>{"--window-display", "LG HDR"});
    REQUIRE(name.has_value());
    CHECK(name->windowDisplay == "LG HDR");

    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--window-display"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--window-display", "1", "--window-display", "2"}).has_value());
    CHECK(coney::usageText().find("--window-display") != std::string_view::npos);
}

TEST_CASE("the sandbox option takes a layout or defaults to the default one, and needs no disc", "[options][sandbox]") {
    auto bare = parse(std::array<std::string_view, 1>{"--sandbox"});
    REQUIRE(bare.has_value());
    CHECK(bare->sandbox == std::string(coney::kDefaultSandbox));
    auto named = parse(std::array<std::string_view, 4>{"--sandbox", "parkour", "--frames", "2"});
    REQUIRE(named.has_value());
    CHECK(named->sandbox == "parkour");
    CHECK(named->frameLimit == 2);
    // An option next is not a name.
    auto followed = parse(std::array<std::string_view, 2>{"--sandbox", "--headless"});
    REQUIRE(followed.has_value());
    CHECK(followed->sandbox == std::string(coney::kDefaultSandbox));
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--sandbox", "--sandbox"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 5>{"--sandbox", "--disc", "x", "--play-level", "a"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--sandbox", "--disc", "x", "--view-character"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 5>{"--sandbox", "--disc", "x", "--load", "a"}).has_value());
    CHECK(coney::usageText().find("--sandbox") != std::string_view::npos);
}

TEST_CASE("the play option names a sandbox as sandbox or sandbox:NAME, with a spawn point", "[options][sandbox]") {
    CHECK(coney::sandboxOfPlayLevel("sandbox") == std::string(coney::kDefaultSandbox));
    CHECK(coney::sandboxOfPlayLevel("sandbox:parkour") == "parkour");
    CHECK_FALSE(coney::sandboxOfPlayLevel("sandbox:").has_value());
    CHECK_FALSE(coney::sandboxOfPlayLevel("sandboxes").has_value());
    CHECK_FALSE(coney::sandboxOfPlayLevel("level99").has_value());

    auto play =
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "sandbox:parkour", "--spawn", "lane"});
    REQUIRE(play.has_value());
    CHECK(play->playLevel == "sandbox:parkour");
    CHECK(play->spawn == "lane");
    // A spawn point belongs to a sandbox.
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--spawn", "a"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--spawn", "a"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "sandbox", "--spawn"}).has_value());
}

TEST_CASE("the trace option names the file a played level's steps are traced to", "[options]") {
    auto play =
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "sandbox:parkour", "--trace", "t.csv"});
    REQUIRE(play.has_value());
    CHECK(play->traceFile == "t.csv");
    // It traces the player, so it needs a played level, and a file.
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--trace", "t.csv"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level2", "--trace"}).has_value());
    CHECK(coney::usageText().find("--trace") != std::string_view::npos);
}

TEST_CASE("the checkpoint option picks a level's checkpoint for the play option", "[options]") {
    auto play = parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level2", "--checkpoint", "3"});
    REQUIRE(play.has_value());
    CHECK(play->checkpoint == 3);
    // Unset without the option: the level starts at checkpoint 1.
    auto plain = parse(std::array<std::string_view, 4>{"--disc", "x", "--play-level", "level2"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->checkpoint.has_value());
    // A whole number from 1 to kMaxCheckpoint, given once.
    for (const std::string_view bad : {"0", "-1", "1.5", "abc", "100", ""}) {
        INFO(std::string(bad));
        CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level2", "--checkpoint", bad})
                        .has_value());
    }
    CHECK_FALSE(parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level2", "--checkpoint", "1",
                                                      "--checkpoint", "2"})
                    .has_value());
    // It belongs to a level: not a sandbox, and not without --play-level.
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "sandbox", "--checkpoint", "1"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--checkpoint", "1"}).has_value());
    CHECK(coney::usageText().find("--checkpoint N") != std::string_view::npos);
}
TEST_CASE("the start option places the player, and optionally the camera, for the play option", "[options]") {
    auto place = parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--start",
                                                       "75.155,41.1354,0.2231,91.909"});
    REQUIRE(place.has_value());
    REQUIRE(place->start.has_value());
    const coney::StartPlace start = place->start.value_or(coney::StartPlace{});
    CHECK(start.x == Approx(75.155F));
    CHECK(start.y == Approx(41.1354F));
    CHECK(start.z == Approx(0.2231F));
    CHECK(start.headingDegrees == Approx(91.909F));
    CHECK_FALSE(start.cameraDistance.has_value());
    // Six numbers add the camera's distance and the heading its view faces; a sandbox takes it too.
    auto withCamera = parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "sandbox", "--start",
                                                            "-1,2.5,0,-90,5.3,89.854"});
    REQUIRE(withCamera.has_value());
    REQUIRE(withCamera->start.has_value());
    const coney::StartPlace camera = withCamera->start.value_or(coney::StartPlace{});
    CHECK(camera.x == -1.0F);
    CHECK(camera.cameraDistance.value_or(0.0F) == Approx(5.3F));
    CHECK(camera.cameraYawDegrees.value_or(0.0F) == Approx(89.854F));
    // Four or six decimal numbers, a distance above 0, given once, and only with --play-level.
    for (const std::string_view bad : {"", "1,2,3", "1,2,3,4,5", "1,2,3,4,0,0", "1,2,3,x", "1,2,3,4,", ",1,2,3"}) {
        INFO(std::string(bad));
        CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--start", bad})
                        .has_value());
    }
    CHECK_FALSE(parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--start", "1,2,3,4",
                                                      "--start", "1,2,3,4"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--start", "1,2,3,4"}).has_value());
    CHECK(coney::usageText().find("--start X,Y,Z,HEADING") != std::string_view::npos);
}

TEST_CASE("the scene option names a scene to play at once in the play option's level", "[options]") {
    auto scene = parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level2", "--scene", "l2_c1"});
    REQUIRE(scene.has_value());
    CHECK(scene->scene.value_or("") == "l2_c1");
    // It follows a level start's other options, in any order.
    auto after = parse(std::array<std::string_view, 8>{"--disc", "x", "--scene", "l99_c5", "--play-level", "level99",
                                                       "--checkpoint", "1"});
    REQUIRE(after.has_value());
    CHECK(after->scene.value_or("") == "l99_c5");
    // It needs its value, a level to play in (not a sandbox, not none) and is given once.
    CHECK_FALSE(parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level2", "--scene"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "sandbox", "--scene", "l2_c1"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--scene", "l2_c1"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level2", "--scene", "l2_c1",
                                                      "--scene", "l2_c1"})
                    .has_value());
    CHECK(coney::usageText().find("--scene NAME") != std::string_view::npos);
}

TEST_CASE("the camera option pins a view with the camera's quaternion and field of view", "[options]") {
    auto pinned = parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--camera",
                                                        "75.5,-41.25,3,0,0,0.7071068,0.7071068"});
    REQUIRE(pinned.has_value());
    REQUIRE(pinned->cameraPin.has_value());
    const coney::CameraPin pin = pinned->cameraPin.value_or(coney::CameraPin{});
    CHECK(pin.x == Approx(75.5F));
    CHECK(pin.y == Approx(-41.25F));
    CHECK(pin.z == Approx(3.0F));
    CHECK(pin.qx == 0.0F);
    CHECK(pin.qz == Approx(0.7071068F));
    CHECK(pin.qw == Approx(0.7071068F));
    CHECK(pin.fieldOfView == 60.0F); // the base camera's, when not given
    auto lens = parse(
        std::array<std::string_view, 6>{"--disc", "x", "--play-level", "sandbox", "--camera", "0,0,0,0,0,0,1,65"});
    REQUIRE(lens.has_value());
    CHECK(lens->cameraPin.value_or(coney::CameraPin{}).fieldOfView == Approx(65.0F));
    // Seven or eight numbers, a quaternion that is not zero, a field of view inside (0, 180), given once, and only with
    // --play-level.
    for (const std::string_view bad : {"", "1,2,3,0,0,0", "1,2,3,0,0,0,1,60,1", "1,2,3,0,0,0,0", "1,2,3,0,0,0,1,0",
                                       "1,2,3,0,0,0,1,180", "1,2,3,0,0,x,1"}) {
        INFO(std::string(bad));
        CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--camera", bad})
                        .has_value());
    }
    CHECK_FALSE(parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--camera",
                                                      "0,0,0,0,0,0,1", "--camera", "0,0,0,0,0,0,1"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--camera", "0,0,0,0,0,0,1"}).has_value());
    CHECK(coney::usageText().find("--camera X,Y,Z,QX,QY,QZ,QW") != std::string_view::npos);
}

TEST_CASE("the scene-only option draws a played level's scene passes alone", "[options]") {
    // Expected: ../engine/renderer.md#comparing: a level frame drawn by both renderers with only what both draw.
    auto only = parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level99", "--scene-only"});
    REQUIRE(only.has_value());
    CHECK(only->sceneOnly);
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--play-level", "level99"})->sceneOnly);
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--scene-only", "--scene-only"})
            .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--scene-only"}).has_value());
    CHECK(coney::usageText().find("--scene-only") != std::string_view::npos);
}

TEST_CASE("the freeze option freezes a played level's world", "[options]") {
    auto frozen = parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level99", "--freeze-world"});
    REQUIRE(frozen.has_value());
    CHECK(frozen->freezeWorld);
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--play-level", "level99"})->freezeWorld);
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--freeze-world",
                                                      "--freeze-world"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--freeze-world"}).has_value());
    CHECK(coney::usageText().find("--freeze-world") != std::string_view::npos);
}

TEST_CASE("the wait-for-control option starts a played level's run when player 1 has control", "[options]") {
    // Expected: Coney's own aid, no counterpart in the original (docs/guides/running-play-level.md#wait-for-control).
    auto waiting =
        parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level99", "--wait-for-control"});
    REQUIRE(waiting.has_value());
    CHECK(waiting->waitForControl);
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--play-level", "level99"})->waitForControl);
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--wait-for-control",
                                                      "--wait-for-control"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--wait-for-control"}).has_value());
    // A sandbox layout has no opening scene to wait out.
    CHECK_FALSE(
        parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "sandbox:yard", "--wait-for-control"})
            .has_value());
    CHECK(coney::usageText().find("--wait-for-control") != std::string_view::npos);
}

TEST_CASE("the light-trace option gives a played level's lighting lab the original's trace", "[options]") {
    // Expected: unverified, #1252 (Coney's own option: docs/guides/realtime-lighting.md#lab-built)
    auto traced =
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--light-trace", "lights.csv"});
    REQUIRE(traced.has_value());
    CHECK(traced->lightTrace == std::optional<std::string>("lights.csv"));
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--play-level", "level99"})->lightTrace);
    CHECK_FALSE(parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--light-trace",
                                                      "a.csv", "--light-trace", "b.csv"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--light-trace", "a.csv"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level99", "--light-trace"}).has_value());
    CHECK(coney::usageText().find("--light-trace FILE") != std::string_view::npos);
    CHECK_FALSE(coney::isPlayerOption("--light-trace"));
}

TEST_CASE("the render size option sizes the frames for a window", "[options]") {
    auto sized =
        parse(std::array<std::string_view, 6>{"--frames", "3", "--screenshot", "a.png", "--render-size", "640x448"});
    REQUIRE(sized.has_value());
    REQUIRE(sized->renderSize.has_value());
    CHECK(sized->renderSize.value_or(coney::RenderSize{}).width == 640);
    CHECK(sized->renderSize.value_or(coney::RenderSize{}).height == 448);
    auto upper = parse(std::array<std::string_view, 2>{"--render-size", "1280X896"});
    REQUIRE(upper.has_value());
    CHECK(upper->renderSize.value_or(coney::RenderSize{}).width == 1280);
    // WxH with whole numbers in range, given once, and only with a window.
    for (const std::string_view bad :
         {"", "640", "640x", "x448", "640x448x2", "15x448", "640x8193", "-640x448", "640.5x448", "640 x448"}) {
        INFO(std::string(bad));
        CHECK_FALSE(parse(std::array<std::string_view, 2>{"--render-size", bad}).has_value());
    }
    CHECK_FALSE(
        parse(std::array<std::string_view, 4>{"--render-size", "640x448", "--render-size", "640x448"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--render-size", "640x448", "--headless"}).has_value());
    CHECK(coney::usageText().find("--render-size WxH") != std::string_view::npos);
}

TEST_CASE("the assets option takes a folder", "[options][sandbox]") {
    auto assets = parse(std::array<std::string_view, 3>{"--sandbox", "--assets", "some/folder"});
    REQUIRE(assets.has_value());
    CHECK(assets->assetsDir == "some/folder");
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--assets"}).has_value());
    CHECK(coney::usageText().find("--assets") != std::string_view::npos);
}

TEST_CASE("the tunables option takes the debug menus' overrides file once", "[options]") {
    auto tuned = parse(std::array<std::string_view, 2>{"--tunables", "my.ini"});
    REQUIRE(tuned.has_value());
    CHECK(tuned->tunablesFile == "my.ini");
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--tunables"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--tunables", "a", "--tunables", "b"}).has_value());
    CHECK(coney::usageText().find("--tunables FILE") != std::string_view::npos);
}

TEST_CASE("the profiles option takes the profile folder once", "[options]") {
    auto given = parse(std::array<std::string_view, 2>{"--profiles", "saves"});
    REQUIRE(given.has_value());
    CHECK(given->profilesDir == "saves");
    CHECK_FALSE(parse(std::array<std::string_view, 0>{})->profilesDir.has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--profiles"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--profiles", "a", "--profiles", "b"}).has_value());
    CHECK(coney::usageText().find("--profiles DIR") != std::string_view::npos);
}

TEST_CASE("the developer overlay option takes a frame count once", "[options]") {
    auto shown = parse(std::array<std::string_view, 2>{"--dev-overlay", "5"});
    REQUIRE(shown.has_value());
    CHECK(shown->devOverlayFrames == 5);
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--dev-overlay"}).has_value());
    auto zero = parse(std::array<std::string_view, 2>{"--dev-overlay", "0"});
    REQUIRE_FALSE(zero.has_value());
    CHECK(zero.error().message.find("--dev-overlay") != std::string::npos);
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--dev-overlay", "1", "--dev-overlay", "2"}).has_value());
    CHECK(coney::usageText().find("--dev-overlay N") != std::string_view::npos);
}

TEST_CASE("the sound options: --no-audio and --audio-test, never together", "[options]") {
    auto plain = parseOptions({});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->noAudio);
    CHECK_FALSE(plain->audioTest);
    auto silent = parse(std::array<std::string_view, 1>{"--no-audio"});
    REQUIRE(silent.has_value());
    CHECK(silent->noAudio);
    auto tone = parse(std::array<std::string_view, 3>{"--audio-test", "--frames", "60"});
    REQUIRE(tone.has_value());
    CHECK(tone->audioTest);
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--audio-test", "--no-audio"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 5>{"--audio-test", "--disc", "x", "--load", "a"}).has_value());
    CHECK(coney::usageText().find("--audio-test") != std::string_view::npos);
}

TEST_CASE("the rumble option names a mode and takes its arena and gang size unless told", "[options]") {
    auto kinghill = parse(std::array<std::string_view, 4>{"--disc", "x", "--rumble", "kinghill"});
    REQUIRE(kinghill.has_value());
    if (!kinghill) {
        return;
    }
    // A local: clang-tidy cannot follow a check through the outer optional.
    const std::optional<coney::RumbleLaunch> kinghillRumble = kinghill->rumble;
    REQUIRE(kinghillRumble.has_value());
    if (!kinghillRumble) {
        return;
    }
    CHECK(kinghillRumble->gameType == 2);
    CHECK(kinghillRumble->arena == 101);
    CHECK(kinghillRumble->gangSize == 3);

    auto wheelchair = parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "wchair", "--arena", "104"});
    REQUIRE(wheelchair.has_value());
    if (!wheelchair) {
        return;
    }
    // A local: clang-tidy cannot follow a check through the outer optional.
    const std::optional<coney::RumbleLaunch> wheelchairRumble = wheelchair->rumble;
    REQUIRE(wheelchairRumble.has_value());
    if (!wheelchairRumble) {
        return;
    }
    CHECK(wheelchairRumble->gameType == 24);
    CHECK(wheelchairRumble->arena == 104);
    CHECK(wheelchairRumble->gangSize == 1);

    // A number names the same mode as its name, and the overrides win.
    auto numeric =
        parse(std::array<std::string_view, 8>{"--disc", "x", "--rumble", "3", "--gang-size", "5", "--arena", "132"});
    REQUIRE(numeric.has_value());
    if (!numeric) {
        return;
    }
    // A local: clang-tidy cannot follow a check through the outer optional.
    const std::optional<coney::RumbleLaunch> numericRumble = numeric->rumble;
    REQUIRE(numericRumble.has_value());
    if (!numericRumble) {
        return;
    }
    CHECK(numericRumble->gameType == 3);
    CHECK(numericRumble->arena == 132);
    CHECK(numericRumble->gangSize == 5);

    // Unset without the option.
    auto plain = parse(std::array<std::string_view, 2>{"--disc", "x"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->rumble.has_value());
}

TEST_CASE("the rumble option refuses a bad mode, listing the valid ones, and bad combinations", "[options]") {
    auto bad = parse(std::array<std::string_view, 4>{"--disc", "x", "--rumble", "kingofthehill"});
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == ErrorCode::InvalidArgument);
    for (const auto& mode : coney::rumbleModeNames()) {
        CHECK(bad.error().message.find(mode.name) != std::string::npos);
    }
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--rumble", "0"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "brawl", "--arena", "100"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "brawl", "--arena", "x"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "brawl", "--gang-size", "10"}).has_value());
    // The arena and gang size mean nothing without --rumble; --rumble needs the disc and is its own run.
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--arena", "101"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--rumble", "brawl"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "brawl", "--play-level", "level2"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--rumble", ""}).has_value());
    // --help still wins over a mistake.
    auto help = parse(std::array<std::string_view, 3>{"--rumble", "nope", "--help"});
    REQUIRE(help.has_value());
    CHECK(help->showHelp);
}

TEST_CASE("the event log option names the file events are written to, on any path", "[options]") {
    auto story = parse(std::array<std::string_view, 4>{"--disc", "x", "--event-log", "e.csv"});
    REQUIRE(story.has_value());
    CHECK(story->eventLogFile == "e.csv");
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--event-log"}).has_value());
    CHECK(coney::usageText().find("--event-log") != std::string_view::npos);
}

TEST_CASE("the pad pipe is test mode and takes the place of an input script", "[options]") {
    auto piped = parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level99", "--pad-pipe"});
    REQUIRE(piped.has_value());
    CHECK(piped->padPipe);
    CHECK(coney::isTestMode(*piped));
    CHECK_FALSE(
        parse(std::array<std::string_view, 4>{"--pad-pipe", "--input-script", "s.txt", "--headless"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--pad-pipe", "--pad-pipe"}).has_value());
}

TEST_CASE("the trace-humans option names the file every human's rows are traced to", "[options]") {
    // A played level and a Rumble match both have humans to trace.
    auto play =
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--trace-humans", "h.csv"});
    REQUIRE(play.has_value());
    CHECK(play->humansTraceFile == "h.csv");
    auto rumble =
        parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "warparty", "--trace-humans", "h.csv"});
    REQUIRE(rumble.has_value());
    CHECK(rumble->humansTraceFile == "h.csv");
    // It needs a game that is played, and a file.
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--trace-humans", "h.csv"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 5>{"--disc", "x", "--rumble", "warparty", "--trace-humans"}).has_value());
    // In a Rumble match --trace traces every human too: the match has no one level to trace the player of.
    auto traced = parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "warparty", "--trace", "t.csv"});
    REQUIRE(traced.has_value());
    CHECK(traced->humansTraceFile == "t.csv");
    CHECK_FALSE(traced->traceFile.has_value());
    CHECK(coney::usageText().find("--trace-humans") != std::string_view::npos);
}

TEST_CASE("giving --record and --record-seconds sets them and test mode", "[options]") {
    auto options =
        parse(std::array<std::string_view, 4>{"--record", "scratch/task/clips/a.mp4", "--record-seconds", "5"});
    REQUIRE(options.has_value());
    CHECK(options->recordPath == "scratch/task/clips/a.mp4");
    CHECK(options->recordSeconds == 5);
    CHECK(coney::isTestMode(*options));
    CHECK(coney::usageText().find("--record-seconds") != std::string_view::npos);
}

TEST_CASE("the record options refuse what cannot work", "[options]") {
    // Past the 10 s cap, or nothing to record.
    CHECK_FALSE(
        parse(std::array<std::string_view, 4>{"--record", "s/t/clips/a.mp4", "--record-seconds", "11"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 4>{"--record", "s/t/clips/a.mp4", "--record-seconds", "0"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--record-seconds", "5"}).has_value());
    // Only into a clips folder, under a plain name.
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--record", "s/t/a.mp4"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 2>{"--record", "s/t/clips/a b.mp4"}).has_value());
    // It reads the window's frames back.
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--record", "s/t/clips/a.mp4", "--headless"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--record"}).has_value());
}

TEST_CASE("the record-from-frame option starts the clip at a frame of play", "[options]") {
    // Expected: unverified, #1533 (debug tooling with no counterpart in the original; the bounds are Coney's own)
    // A scripted run can be longer than the clip: only the seconds from that frame on are recorded.
    auto options =
        parse(std::array<std::string_view, 9>{"--disc", "x", "--play-level", "level99", "--record", "s/t/clips/a.mp4",
                                              "--record-from-frame", "2100", "--skip-movies"});
    REQUIRE(options.has_value());
    CHECK(options->recordFromFrame == 2100);
    CHECK(options->recordSeconds == std::nullopt);
    CHECK(coney::usageText().find("--record-from-frame") != std::string_view::npos);
    // Unset, the clip starts with the level's first frame of play.
    auto plain =
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--record", "s/t/clips/a.mp4"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->recordFromFrame.has_value());
}

TEST_CASE("the record-from-frame option refuses what cannot work", "[options]") {
    // Expected: unverified, #1533 (debug tooling with no counterpart in the original; the bounds are Coney's own)
    // Each refusal says what the option needs, not that the argument is unknown, as an engine without it would.
    const auto refusal = [](auto args) {
        const auto result = parse(args);
        return result.has_value() ? std::string{} : result.error().message;
    };
    // It sets where the clip starts, so it needs a clip.
    CHECK(
        refusal(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--record-from-frame", "30"})
            .find("needs --record") != std::string::npos);
    // A whole number of frames, and not past a sensible run (a million frames is over nine hours).
    for (const std::string_view bad : {"-1", "abc", "1x", "", "1000001"}) {
        CHECK(refusal(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--record",
                                                      "s/t/clips/a.mp4", "--record-from-frame", bad})
                  .find("record-from-frame needs") != std::string::npos);
    }
}

TEST_CASE("the record-from-frame option without a level counts the run's frames from boot", "[options]") {
    // Expected: unverified, #1533 (debug tooling with no counterpart in the original; the bounds are Coney's own)
    // A clip of a menu reached through the front end starts at a frame of the run.
    auto options = parse(
        std::array<std::string_view, 6>{"--disc", "x", "--record", "s/t/clips/a.mp4", "--record-from-frame", "420"});
    REQUIRE(options.has_value());
    CHECK(options->recordFromFrame == 420);
    CHECK_FALSE(options->playLevel.has_value());
}

TEST_CASE("the record-from-frame option starts a net-view guest's clip at a frame of the host's level", "[options]") {
    // Expected: unverified, #1333 (debug tooling with no counterpart in the original; the guest's frames count from the
    // frame its client game first has the host's level, as a played level's from its first frame of play)
    auto framed = parse(std::array<std::string_view, 9>{"--disc", "x", "--join", "127.0.0.1:27615", "--net-view",
                                                        "--record", "s/t/clips/a.mp4", "--record-from-frame", "150"});
    REQUIRE(framed.has_value());
    CHECK(framed->recordFromFrame == 150);
    // A guest that draws its own game has no level's frames to count from, so it is still refused.
    const auto own = parse(std::array<std::string_view, 6>{"--join", "127.0.0.1:27615", "--record", "s/t/clips/a.mp4",
                                                           "--record-from-frame", "150"});
    REQUIRE_FALSE(own.has_value());
    CHECK(own.error().message.find("needs --play-level or --net-view") != std::string::npos);
}

TEST_CASE("the record-from-frame option on a guest with a level counts that level's frames", "[options]") {
    // Expected: unverified, #1333 (debug tooling with no counterpart in the original; a guest given --play-level
    // counts from that level's first frame of play, as before from-boot clips were added)
    const auto levelled =
        parse(std::array<std::string_view, 10>{"--disc", "x", "--join", "127.0.0.1:27615", "--play-level", "level99",
                                               "--record", "s/t/clips/a.mp4", "--record-from-frame", "150"});
    REQUIRE(levelled.has_value());
    CHECK(levelled->recordFromFrame == 150);
}

TEST_CASE("the ai-player option hands player 1 to the AI in a Rumble match, and needs one", "[options]") {
    auto handed = parse(std::array<std::string_view, 9>{"--disc", "x", "--rumble", "1", "--arena", "102", "--gang-size",
                                                        "9", "--ai-player"});
    REQUIRE(handed.has_value());
    if (!handed) {
        return;
    }
    // A local: clang-tidy cannot follow a check through the outer optional.
    const std::optional<coney::RumbleLaunch> launch = handed->rumble;
    REQUIRE(launch.has_value());
    if (!launch) {
        return;
    }
    CHECK(launch->aiPlayer);
    CHECK(launch->gameType == 1);
    CHECK(launch->arena == 102);
    CHECK(launch->gangSize == 9);
    // Off unless asked for.
    auto plain = parse(std::array<std::string_view, 4>{"--disc", "x", "--rumble", "warparty"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->rumble.value_or(coney::RumbleLaunch{}).aiPlayer);
    // Only a Rumble match hands the player over, and only once.
    CHECK_FALSE(parse(std::array<std::string_view, 3>{"--disc", "x", "--ai-player"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level99", "--ai-player"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "1", "--ai-player", "--ai-player"})
                    .has_value());
    CHECK(coney::usageText().find("--ai-player") != std::string_view::npos);
}

TEST_CASE("the ai-seed option varies the AI's random draws of a played level or a Rumble match", "[options]") {
    auto rumble = parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "1", "--ai-seed", "17"});
    REQUIRE(rumble.has_value());
    CHECK(rumble->aiSeed == std::optional<std::uint32_t>(17));
    auto play =
        parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--ai-seed", "2147483647"});
    REQUIRE(play.has_value());
    CHECK(play->aiSeed == std::optional<std::uint32_t>(2147483647));
    // Unset without the option.
    auto plain = parse(std::array<std::string_view, 4>{"--disc", "x", "--rumble", "1"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->aiSeed.has_value());
    // A whole number from 0, for a played game, given once.
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "1", "--ai-seed", "-1"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--rumble", "1", "--ai-seed", "x"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 5>{"--disc", "x", "--rumble", "1", "--ai-seed"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--ai-seed", "3"}).has_value());
    CHECK_FALSE(
        parse(std::array<std::string_view, 8>{"--disc", "x", "--rumble", "1", "--ai-seed", "3", "--ai-seed", "4"})
            .has_value());
    CHECK(coney::usageText().find("--ai-seed") != std::string_view::npos);
}

TEST_CASE("the network flags take a port, an address or both", "[options]") {
    const auto bare = parse(std::array<std::string_view, 2>{"--host", "--headless"});
    REQUIRE(bare.has_value());
    const coney::NetEndpoint everywhere = coney::test::got(bare->netHost);
    CHECK(everywhere.address.empty());
    CHECK(everywhere.port == coney::kDefaultNetPort);
    CHECK(bare->headless);

    const auto port = parse(std::array<std::string_view, 2>{"--host", "0"});
    REQUIRE(port.has_value());
    CHECK(coney::test::got(port->netHost).port == 0);

    const auto local = parse(std::array<std::string_view, 2>{"--host", "127.0.0.1:7777"});
    REQUIRE(local.has_value());
    const coney::NetEndpoint loopback = coney::test::got(local->netHost);
    CHECK(loopback.address == "127.0.0.1");
    CHECK(loopback.port == 7777);

    const auto join = parse(std::array<std::string_view, 4>{"--join", "example.lan", "--net-name", "Swan"});
    REQUIRE(join.has_value());
    const coney::NetEndpoint server = coney::test::got(join->netJoin);
    CHECK(server.address == "example.lan");
    CHECK(server.port == coney::kDefaultNetPort);
    CHECK(join->netName == "Swan");

    const auto joinPort = parse(std::array<std::string_view, 2>{"--join", "10.0.0.2:30000"});
    REQUIRE(joinPort.has_value());
    CHECK(coney::test::got(joinPort->netJoin).port == 30000);
}

TEST_CASE("bad network flags are refused", "[options]") {
    const auto refused = [](auto args) {
        const auto result = parse(args);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ErrorCode::InvalidArgument);
    };
    refused(std::array<std::string_view, 1>{"--join"});
    refused(std::array<std::string_view, 2>{"--join", "server:0"});
    refused(std::array<std::string_view, 2>{"--join", ":27615"});
    refused(std::array<std::string_view, 2>{"--join", "server:"});
    refused(std::array<std::string_view, 2>{"--host", "70000"});
    refused(std::array<std::string_view, 2>{"--host", "a:b"});
    refused(std::array<std::string_view, 4>{"--host", "1", "--host", "2"});
    refused(std::array<std::string_view, 3>{"--host", "--join", "server"});
    refused(std::array<std::string_view, 1>{"--net-name"});
}

TEST_CASE("the network test files: the state digest, the snapshot digests and a session's record and replay",
          "[options]") {
    // Expected: unverified, #558 (Coney's own options, docs/guides/multiplayer.md#digest)
    const auto host = parse(std::array<std::string_view, 9>{"--headless", "--host", "127.0.0.1:0", "--digest", "d.txt",
                                                            "--digest-net", "n.txt", "--net-record", "r.txt"});
    REQUIRE(host.has_value());
    CHECK(host->digestFile == std::optional<std::string>("d.txt"));
    CHECK(host->netDigestFile == std::optional<std::string>("n.txt"));
    CHECK(host->netRecordFile == std::optional<std::string>("r.txt"));
    CHECK_FALSE(host->netReplayFile.has_value());

    const auto join =
        parse(std::array<std::string_view, 5>{"--headless", "--join", "127.0.0.1:1", "--digest-net", "n"});
    REQUIRE(join.has_value());
    CHECK(join->netDigestFile == std::optional<std::string>("n"));

    // The digest alone works offline: the offline run is what a session must not change.
    const auto offline = parse(std::array<std::string_view, 5>{"--headless", "--digest", "d.txt", "--net-replay", "r"});
    REQUIRE(offline.has_value());
    CHECK(offline->netReplayFile == std::optional<std::string>("r"));
    // The digest makes a run test mode, as its lines are by step.
    CHECK(coney::isTestMode(*parse(std::array<std::string_view, 2>{"--digest", "d.txt"})));

    const auto refused = [](auto args, std::string_view why) {
        const auto result = parse(args);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ErrorCode::InvalidArgument);
        CHECK(result.error().message.find(why) != std::string::npos);
    };
    refused(std::array<std::string_view, 2>{"--digest-net", "n"}, "--digest-net needs --host or --join");
    refused(std::array<std::string_view, 4>{"--join", "server", "--net-record", "r"}, "--net-record needs --host");
    refused(std::array<std::string_view, 4>{"--host", "0", "--net-replay", "r"}, "--net-replay cannot be combined");
    refused(std::array<std::string_view, 1>{"--digest"}, "--digest");
}

TEST_CASE("the stall option stalls a host for a number of milliseconds, and only a host", "[options]") {
    // Expected: Coney's own test aid (docs/guides/multiplayer.md#two-processes)
    const auto host =
        parse(std::array<std::string_view, 5>{"--headless", "--host", "127.0.0.1:0", "--net-stall", "3000"});
    REQUIRE(host.has_value());
    CHECK(host->netStallMs == std::optional<std::uint32_t>(3000));
    const auto plain = parse(std::array<std::string_view, 1>{"--headless"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->netStallMs.has_value());

    const auto refused = [](auto args, std::string_view why) {
        const auto result = parse(args);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().message.find(why) != std::string::npos);
    };
    refused(std::array<std::string_view, 4>{"--join", "server", "--net-stall", "10"}, "--net-stall needs --host");
    refused(std::array<std::string_view, 4>{"--host", "0", "--net-stall", "0"}, "--net-stall");
    refused(std::array<std::string_view, 4>{"--host", "0", "--net-stall", "10001"}, "--net-stall");
    refused(std::array<std::string_view, 6>{"--host", "0", "--net-stall", "5", "--net-stall", "5"}, "given twice");
    // The stall sits in test mode's frame wait, so a real-time host would neither stall nor say so.
    refused(std::array<std::string_view, 4>{"--host", "0", "--net-stall", "10"}, "--net-stall needs test mode");
}

// Expected: unverified, #1603 (Coney's own option, docs/guides/client-world.md#client-game)
TEST_CASE("the net-view option makes a guest the client game, and needs --join", "[options]") {
    const auto view = parse(std::array<std::string_view, 3>{"--join", "127.0.0.1:1", "--net-view"});
    REQUIRE(view.has_value());
    CHECK(view->netView);
    const auto plain = parse(std::array<std::string_view, 2>{"--join", "127.0.0.1:1"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->netView);

    const auto refused = [](auto args) {
        const auto result = parse(args);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ErrorCode::InvalidArgument);
        CHECK(result.error().message.find("--net-view needs --join") != std::string::npos);
    };
    refused(std::array<std::string_view, 1>{"--net-view"});
    refused(std::array<std::string_view, 3>{"--host", "0", "--net-view"});
}

// Expected: unverified, #1603 (Coney's own option, docs/guides/client-world.md#client-game)
TEST_CASE("the net-view option refuses every other mode beside it", "[options]") {
    const auto refused = [](auto args) {
        const auto result = parse(args);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ErrorCode::InvalidArgument);
        CHECK(result.error().message.find("--net-view is the guest's whole game") != std::string::npos);
    };
    refused(std::array<std::string_view, 4>{"--join", "127.0.0.1:1", "--net-view", "--sandbox"});
    refused(std::array<std::string_view, 5>{"--join", "127.0.0.1:1", "--net-view", "--play-level", "level99"});
    refused(std::array<std::string_view, 5>{"--join", "127.0.0.1:1", "--net-view", "--load", "x"});
    refused(std::array<std::string_view, 5>{"--join", "127.0.0.1:1", "--net-view", "--view-txd", "x"});
    refused(std::array<std::string_view, 5>{"--join", "127.0.0.1:1", "--net-view", "--view-sheet", "x"});
    refused(std::array<std::string_view, 6>{"--join", "127.0.0.1:1", "--net-view", "--view-text", "x", "y"});
    refused(std::array<std::string_view, 5>{"--join", "127.0.0.1:1", "--net-view", "--view-world", "x"});
    refused(std::array<std::string_view, 5>{"--join", "127.0.0.1:1", "--net-view", "--view-character", "x"});
    refused(std::array<std::string_view, 5>{"--join", "127.0.0.1:1", "--net-view", "--test-card", "x"});
}

TEST_CASE("the bench options measure a played level with fighters spawned", "[options]") {
    auto bench =
        parse(std::array<std::string_view, 12>{"--disc", "x", "--play-level", "level99", "--frames", "300", "--bench",
                                               "out.json", "--bench-fighters", "100", "--bench-warmup", "30"});
    REQUIRE(bench.has_value());
    CHECK(bench->benchFile == std::optional<std::string>("out.json"));
    CHECK(bench->benchFighters == std::optional<int>(100));
    CHECK(bench->benchWarmup == std::optional<int>(30));
    // The fighters and the warm-up default to none and 60 frames.
    auto plain = parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--frames", "300",
                                                       "--bench", "out.json"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->benchFighters.has_value());
    CHECK_FALSE(plain->benchWarmup.has_value());
    // A played level for a number of frames, more than the warm-up.
    CHECK_FALSE(
        parse(std::array<std::string_view, 6>{"--disc", "x", "--frames", "300", "--bench", "out.json"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--bench", "out.json"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--frames", "60",
                                                      "--bench", "out.json"})
                    .has_value());
    // The fighters from 0 to 1000, and only with --bench.
    CHECK_FALSE(parse(std::array<std::string_view, 10>{"--disc", "x", "--play-level", "level99", "--frames", "300",
                                                       "--bench", "out.json", "--bench-fighters", "1001"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--frames", "300",
                                                      "--bench-fighters", "10"})
                    .has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--frames", "300",
                                                      "--bench-warmup", "10"})
                    .has_value());
    CHECK(coney::usageText().find("--bench-fighters") != std::string_view::npos);
}

TEST_CASE("the run log options take a file and the verbose categories", "[options]") {
    using coney::logging::Category;
    auto none = parseOptions({});
    REQUIRE(none.has_value());
    CHECK_FALSE(none->logFile.has_value());
    CHECK(none->logVerbose.empty());

    auto both = parse(std::array<std::string_view, 4>{"--log-file", "run.log", "--log-verbose", "ai,combat"});
    REQUIRE(both.has_value());
    CHECK(both->logFile == "run.log");
    CHECK(both->logVerbose == std::vector<Category>{Category::Ai, Category::Combat});

    auto all = parse(std::array<std::string_view, 2>{"--log-verbose", "all"});
    REQUIRE(all.has_value());
    CHECK(all->logVerbose.size() == coney::logging::kCategoryCount);
}

TEST_CASE("the run log options refuse an unknown category, a missing value and a repeat", "[options]") {
    auto unknown = parse(std::array<std::string_view, 2>{"--log-verbose", "ai,physics"});
    REQUIRE_FALSE(unknown.has_value());
    CHECK(unknown.error().code == ErrorCode::InvalidArgument);
    CHECK(unknown.error().message.find("--log-verbose") != std::string::npos);
    CHECK(unknown.error().message.find("physics") != std::string::npos);
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--log-verbose"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 1>{"--log-file"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--log-file", "a", "--log-file", "b"}).has_value());
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--log-verbose", "ai", "--log-verbose", "combat"}).has_value());
}

TEST_CASE("installing takes the disc, the install folder and --verify", "[options]") {
    auto result = parse(std::to_array<std::string_view>({"--install", "H:/", "--data", "D:/Coney", "--verify"}));
    REQUIRE(result.has_value());
    CHECK(result->installFrom == "H:/");
    CHECK(result->dataPath == "D:/Coney");
    CHECK(result->verifyInstall);
    CHECK(coney::usageText().find("--install DISC") != std::string_view::npos);
}

TEST_CASE("installing refuses a missing install folder and anything that starts the game", "[options]") {
    auto noData = parse(std::to_array<std::string_view>({"--install", "H:/"}));
    REQUIRE_FALSE(noData.has_value());
    CHECK(noData.error().code == ErrorCode::InvalidArgument);
    CHECK(noData.error().message.find("--data") != std::string::npos);
    auto withPlay =
        parse(std::to_array<std::string_view>({"--install", "H:/", "--data", "D:/C", "--play-level", "level99"}));
    REQUIRE_FALSE(withPlay.has_value());
    CHECK(withPlay.error().message.find("runs on its own") != std::string::npos);
    auto withHost = parse(std::to_array<std::string_view>({"--install", "H:/", "--data", "D:/C", "--host"}));
    REQUIRE_FALSE(withHost.has_value());
    CHECK(withHost.error().message.find("runs on its own") != std::string::npos);
    auto verifyAlone = parse(std::to_array<std::string_view>({"--verify"}));
    REQUIRE_FALSE(verifyAlone.has_value());
    auto twice = parse(std::to_array<std::string_view>({"--install", "H:/", "--install", "I:/", "--data", "D:/C"}));
    REQUIRE_FALSE(twice.has_value());
}

TEST_CASE("an install folder's copy of the disc plays through --data", "[options]") {
    auto result = parse(std::to_array<std::string_view>({"--data", "D:/Coney", "--play-level", "level99"}));
    REQUIRE(result.has_value());
    CHECK(result->dataPath == "D:/Coney");
    CHECK(result->discPath == "D:/Coney/game/ps2");
    CHECK(coney::installGameFolder("D:/Coney/") == "D:/Coney/game/ps2");
    auto both = parse(std::to_array<std::string_view>({"--data", "D:/Coney", "--disc", "H:/"}));
    REQUIRE_FALSE(both.has_value());
    CHECK(both.error().message.find("cannot be combined") != std::string::npos);
}

TEST_CASE("with neither --disc nor --data the install beside the executable is played", "[options]") {
    const std::array<std::string_view, 2> args{"--play-level", "level99"};
    auto beside = coney::parseOptions(args, coney::OptionSet::All, std::string_view("C:/Games/Coney"));
    REQUIRE(beside.has_value());
    CHECK(beside->dataPath == "C:/Games/Coney");
    CHECK(beside->discPath == "C:/Games/Coney/game/ps2");
    // A disc on the command line wins over the install.
    const std::array<std::string_view, 2> withDisc{"--disc", "H:/"};
    auto disc = coney::parseOptions(withDisc, coney::OptionSet::All, std::string_view("C:/Games/Coney"));
    REQUIRE(disc.has_value());
    CHECK(disc->discPath == "H:/");
    CHECK_FALSE(disc->dataPath.has_value());
    // Without an install beside it, --play-level still needs a disc.
    auto none = coney::parseOptions(args);
    REQUIRE_FALSE(none.has_value());
}

TEST_CASE("the give option fills player 1's inventory in a played level", "[options]") {
    auto given = parse(
        std::array<std::string_view, 8>{"--disc", "x", "--play-level", "level99", "--give", "3,2", "--give", "2,100"});
    REQUIRE(given.has_value());
    REQUIRE(given->gives.size() == 2);
    CHECK(given->gives[0].item == 3);
    CHECK(given->gives[0].count == 2);
    CHECK(given->gives[1].item == 2);
    CHECK(given->gives[1].count == 100);
    // An item beyond the 23 slots, a count beyond the most, a missing part or no level: refused.
    for (const std::string_view bad : {"23,1", "3,10000", "3", "3,", ",2", "-1,2", "3,2,1"}) {
        INFO(bad);
        CHECK_FALSE(parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level99", "--give", bad})
                        .has_value());
    }
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--give", "3,2"}).has_value());
    CHECK(coney::usageText().find("--give ITEM,COUNT") != std::string_view::npos);
}

TEST_CASE("the complete-levels option starts a played level from a story save with those levels complete",
          "[options]") {
    // Expected: unverified, Coney's own debug option (docs/guides/running-play-level.md#complete-levels)
    auto given = parse(
        std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level95", "--complete-levels", "84,82,92"});
    REQUIRE(given.has_value());
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    CHECK(given->completeLevels == std::vector<int>{84, 82, 92});
    // A level number past 255 or below 1, an empty part, a sign or no level: refused.
    for (const std::string_view bad : {"", "84,", ",84", "0", "256", "-1", "84;82", "8 4"}) {
        INFO(bad);
        CHECK_FALSE(
            parse(std::array<std::string_view, 6>{"--disc", "x", "--play-level", "level95", "--complete-levels", bad})
                .has_value());
    }
    CHECK_FALSE(parse(std::array<std::string_view, 4>{"--disc", "x", "--complete-levels", "84"}).has_value());
    // A developer's option: the release build's player options refuse it.
    const std::array<std::string_view, 6> release{"--disc", "x", "--play-level", "level95", "--complete-levels", "84"};
    CHECK_FALSE(parseOptions(std::span<const std::string_view>(release), coney::OptionSet::Player).has_value());
    CHECK(coney::usageText().find("--complete-levels N,N...") != std::string_view::npos);
}

TEST_CASE("the cpu-skinning option is off unless given and is listed in the usage text", "[options]") {
    // Expected: ../guides/performance.md#gpu-skinning, Coney's own debug option (no counterpart in the original)
    auto on = parse(std::array<std::string_view, 5>{"--disc", "x", "--play-level", "level95", "--cpu-skinning"});
    REQUIRE(on.has_value());
    CHECK(on->cpuSkinning);
    auto off = parse(std::array<std::string_view, 4>{"--disc", "x", "--play-level", "level95"});
    REQUIRE(off.has_value());
    CHECK_FALSE(off->cpuSkinning);
    CHECK(coney::usageText().find("--cpu-skinning") != std::string_view::npos);
}
