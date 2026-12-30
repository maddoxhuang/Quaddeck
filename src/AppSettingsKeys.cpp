// App: the settings window by the keyboard. Its keys are the player's, as
// they always were, until Tab is pressed in it: from then on a ring stands
// round a page's name or a control (SettingsWindow::ring), and the keys that
// move it and press what it is round are the window's own. Esc, or a press
// of the mouse, takes it away and gives them back. Where the ring can stand,
// what a press there is and how far the page scrolls for it are
// SettingsPanel.hpp's, shared with the painter; a press goes the way a click
// does (activateSettingsHit).

#include "App.hpp"
#include "AppInternal.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace quaddeck {

using namespace app_internal;

namespace {

// Bit 30 of a key message's lParam: the key was down already.
bool keyRepeats(LPARAM lParam) { return (lParam & (1LL << 30)) != 0; }

bool digitKey(WPARAM key) { return (key >= '0' && key <= '9') || (key >= VK_NUMPAD0 && key <= VK_NUMPAD9); }

}  // namespace

// ---------------------------------------------------------------------------
// The keys

bool App::settingsRingKey(WPARAM key, LPARAM lParam, bool alt) {
    auto& settings = settingsWindow_;
    const bool repeat = keyRepeats(lParam);
    // Whether the ring is still there or not.
    if (settingsRingKeySpent(key, lParam)) return true;
    if (alt || keyHeld(VK_CONTROL)) return false;
    if (!settings.ring) {
        // Tab starts it, and does no more than show it: on the page's name,
        // or on the first result where a search's stand in the page's place.
        // Tab moved to Back or to the settings' own key closes the window as
        // that key does; Shift+Tab is the ring's then.
        if (key != VK_TAB) return false;
        if (const auto owner = keyChordOwner(keyBindings_, keyChordOf(key, alt));
            owner && (owner->first == KeyAction::Back || owner->first == KeyAction::Settings)) return false;
        if (repeat) return true;
        settings.ringKey = key;
        settings.ringKeyActs = true;
        refreshSettingsRing();
        const auto first = settingsSearching() ? panelRingStep(settings.rows, std::nullopt, 1) : std::nullopt;
        if (first) ringOnSettingsStop(*first);
        else ringOnSettingsPages();
        return true;
    }
    // The key Back has takes the ring away in settingsWindowShortcut; so
    // does Esc, whatever Back has.
    if (keyActionFor(keyBindings_, keyChordOf(key, alt)) == KeyAction::Back) return false;
    switch (key) {
    case VK_ESCAPE:
        if (!repeat) settingsRingBack();
        spendSettingsRingKey(key);
        return true;
    case VK_TAB:
    case VK_UP:
    case VK_DOWN:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_RETURN:
    case VK_SPACE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
        break;
    default:
        // A digit on the number starts typing it: the player's digits switch
        // sounds, and 0 sets every offset back.
        if (repeat || !digitKey(key) || keyHeld(VK_SHIFT) || !settingsRingOnNumber()) return false;
        break;
    }
    // Held since before the ring was there, or since a list or a number had
    // the keys: that press was never the ring's.
    if (repeat && key != settings.ringKey) return true;
    if (!repeat) {
        settings.ringKey = key;
        settings.ringKeyActs = true;
    }
    refreshSettingsRing();
    // What the ring was round has gone from under it: the key was for that.
    if (!settings.ring || !settings.ringKeyActs) return true;
    const bool back = key == VK_UP || key == VK_LEFT || (key == VK_TAB && keyHeld(VK_SHIFT));
    const int direction = back ? -1 : 1;
    if (settings.ring->onPages) {
        settingsRingPagesKey(key, repeat, direction);
        return true;
    }
    // Scrolled away with the wheel, it is only shown again.
    if (panelRingControl(settings.layout, settings.rows, settings.ring->stop).visible() &&
        !panelRingInView(settings.layout, settings.rows, settings.ring->stop)) {
        showSettingsRing();
        settings.ringKeyActs = false;
        return true;
    }
    if (settings.ring->held && key != VK_LEFT && key != VK_RIGHT && key != VK_RETURN) {
        // The band held has Up and Down, and Tab lets go of it; the keys
        // that would take the ring elsewhere do nothing.
        if (key == VK_UP || key == VK_DOWN) {
            settingsRingBandStep(key == VK_UP ? 1 : -1);
        } else if (key == VK_TAB) {
            settings.ring->held = false;
            settings.ringKeyActs = false;
        }
        return true;
    }
    switch (key) {
    case VK_TAB: stepSettingsRing(direction, true); break;
    case VK_UP:
    case VK_DOWN: stepSettingsRing(direction, false); break;
    case VK_LEFT:
    case VK_RIGHT: settingsRingSideways(direction); break;
    case VK_HOME:
    case VK_END:
        if (const auto end = panelRingStep(settings.rows, std::nullopt, key == VK_HOME ? 1 : -1)) ringOnSettingsStop(*end);
        break;
    case VK_PRIOR:
    case VK_NEXT:
        ringOnSettingsStop(panelRingPage(settings.layout, settings.rows, settings.ring->stop, key == VK_NEXT ? 1 : -1));
        break;
    case VK_RETURN:
    case VK_SPACE:
        // They act when they come up.
        if (!repeat) settings.ringPress = settingsRingPressNow(key);
        break;
    default:
        // A digit: its character comes after the key, into the number just
        // begun, whose digits are all chosen and make way for it.
        beginSpinEdit(settings.ring->stop.row, -1.0F);
        settings.ringKeyActs = false;
        break;
    }
    return true;
}

bool App::settingsRingKeySpent(WPARAM key, LPARAM lParam) const {
    return keyRepeats(lParam) && key == settingsWindow_.ringKey && !settingsWindow_.ringKeyActs;
}

void App::spendSettingsRingKey(WPARAM key) {
    settingsWindow_.ringKey = key;
    settingsWindow_.ringKeyActs = false;
}

bool App::settingsRingOnNumber() const {
    const auto& settings = settingsWindow_;
    if (!settings.ring || settings.ring->onPages) return false;
    const int row = settings.ring->stop.row;
    return row >= 0 && static_cast<std::size_t>(row) < settings.rows.size() &&
           settings.rows[static_cast<std::size_t>(row)].spinBox;
}

// On the page names. Up and Down show a page a press: a held key would run
// through them all, and some look for cards and displays as they show.
void App::settingsRingPagesKey(WPARAM key, bool repeat, int direction) {
    auto& settings = settingsWindow_;
    switch (key) {
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END: {
        const int tab = key == VK_HOME ? 0 : key == VK_END ? kSettingsTabCount - 1
                                           : static_cast<int>(settingsTab_) + direction;
        if (repeat || tab < 0 || tab >= kSettingsTabCount) return;
        activateSettingsHit({PanelHitKind::Tab, -1, tab});
        ringOnSettingsPages();
        return;
    }
    case VK_TAB:
        // Round: the search box, the pages, the controls.
        if (direction > 0) {
            if (const auto first = panelRingFirstInView(settings.layout, settings.rows)) {
                ringOnSettingsStop(*first);
                return;
            }
        }
        ringOnSettingsSearch();
        return;
    case VK_RIGHT:
        // Held on, it would change the slider it came to.
        enterSettingsPage();
        settings.ringKeyActs = false;
        return;
    case VK_RETURN:
    case VK_SPACE:
        if (!repeat) settings.ringPress = settingsRingPressNow(key);
        return;
    default:
        return;
    }
}

// Down, Enter and Tab lead out of the search box, where they did nothing.
// An input method composing in it has them first: they come as VK_PROCESSKEY.
bool App::settingsSearchRingKey(WPARAM key, LPARAM lParam, bool alt) {
    auto& settings = settingsWindow_;
    if (key != VK_DOWN && key != VK_RETURN && key != VK_TAB) return false;
    if (alt || keyHeld(VK_CONTROL)) return false;
    const bool repeat = keyRepeats(lParam);
    if (repeat && (key != settings.ringKey || !settings.ringKeyActs)) return true;
    settings.ringKey = key;
    settings.ringKeyActs = true;
    // The results of what is typed now, not of the last frame.
    refreshSettingsRing();
    if (key == VK_RETURN) {
        if (repeat || settings.results.empty()) return true;
        const SettingsWindow::SearchResult target = settings.results.front();
        revealSettingsResult(0);
        ringOnSettingsResult(target);
        return true;
    }
    const bool back = key == VK_TAB && keyHeld(VK_SHIFT);
    const bool rows = back || settingsSearching();
    const auto stop = rows ? panelRingStep(settings.rows, std::nullopt, back ? -1 : 1) : std::nullopt;
    if (stop) ringOnSettingsStop(*stop);
    else ringOnSettingsPages();
    return true;
}

bool App::settingsKeysElsewhere() const {
    const auto& settings = settingsWindow_;
    return settings.dropDown || settings.spinEdit || settings.searchFocused || capturingKey();
}

void App::settingsRingOtherKey(WPARAM key) {
    auto& press = settingsWindow_.ringPress;
    // Its own key too, once that goes to a list or a box opened since.
    if (press && (press->key != key || settingsKeysElsewhere())) press.reset();
}

void App::settingsRingKeyUp(WPARAM key) {
    auto& settings = settingsWindow_;
    if (key == settings.ringKey) {
        settings.ringKey = 0;
        settings.ringKeyActs = false;
    }
    if (!settings.ringPress || settings.ringPress->key != key) return;
    const SettingsWindow::RingPress press = std::move(*settings.ringPress);
    settings.ringPress.reset();
    if (settingsKeysElsewhere()) return;
    refreshSettingsRing();
    // Only what the key went down on, as it was then: a button that became
    // another one meanwhile is not pressed.
    if (settingsRingPressNow(key) != press) return;
    if (press.kind == PanelHitKind::Tab) {
        enterSettingsPage();
        return;
    }
    const PanelHit hit = panelRingHit(settings.rows, settings.ring->stop);
    if (hit.kind == PanelHitKind::Item) {
        const int index = settings.rows[static_cast<std::size_t>(hit.row)].param;
        if (index < 0 || static_cast<std::size_t>(index) >= settings.results.size()) return;
        const SettingsWindow::SearchResult target = settings.results[static_cast<std::size_t>(index)];
        activateSettingsHit(hit);
        ringOnSettingsResult(target);
        return;
    }
    if (hit.kind == PanelHitKind::Slider) {
        // A band of the equalizer: Up and Down are its own until it is let
        // go. They would else change it as the ring came by.
        settings.ring->held = !settings.ring->held;
        return;
    }
    if (hit.kind == PanelHitKind::Field) {
        beginSpinEdit(hit.row, -1.0F);
        return;
    }
    activateSettingsHit(hit);
    keepSettingsKeyboard();
}

void App::keepSettingsKeyboard() {
    const auto& settings = settingsWindow_;
    if (!settings.open || !settings.window || !window_ || GetActiveWindow() != window_) return;
    // SetActiveWindow: with another program in front by now, it stays there.
    SetActiveWindow(settings.window);
}

std::optional<App::SettingsWindow::RingPress> App::settingsRingPressNow(WPARAM key) const {
    const auto& settings = settingsWindow_;
    if (!settings.ring) return std::nullopt;
    SettingsWindow::RingPress press;
    press.key = key;
    if (settings.ring->onPages) {
        press.kind = PanelHitKind::Tab;
        press.part = static_cast<int>(settingsTab_);
        return press;
    }
    const PanelRingStop& stop = settings.ring->stop;
    if (!panelRingInView(settings.layout, settings.rows, stop)) return std::nullopt;
    const PanelRow& row = settings.rows[static_cast<std::size_t>(stop.row)];
    if (!row.enabled) return std::nullopt;
    const PanelHit hit = panelRingHit(settings.rows, stop);
    // A rail has nothing to press. A key box waits, and a band is held, at
    // Enter alone: Space there is a hand that means to pause, and the next
    // key would be the box's.
    if (hit.kind == PanelHitKind::None || (hit.kind == PanelHitKind::Slider && row.kind != PanelRowKind::Equalizer)) {
        return std::nullopt;
    }
    if (key != VK_RETURN && (row.kind == PanelRowKind::Shortcut || row.kind == PanelRowKind::Equalizer)) return std::nullopt;
    press.kind = hit.kind;
    press.id = row.id;
    // A video's setting is that video's, wherever it stands now.
    press.pane = settingsRingPane(row, hit.part);
    press.param = press.pane >= 0 ? -1 : panelRowParam(row, hit.part);
    press.part = hit.part;
    press.label = row.label;
    if (hit.part >= 0 && static_cast<std::size_t>(hit.part) < row.options.size()) {
        press.caption = row.options[static_cast<std::size_t>(hit.part)];
    }
    return press;
}

bool App::settingsRingBack() {
    auto& settings = settingsWindow_;
    if (!settings.ring) return false;
    if (settings.ring->held) {
        settings.ring->held = false;
        settings.ringPress.reset();
        return true;
    }
    dropSettingsRing();
    return true;
}

void App::dropSettingsRing() {
    auto& settings = settingsWindow_;
    settings.ring.reset();
    settings.ringPress.reset();
    settings.ringKeyActs = false;
}

void App::dropSettingsRingKeys() {
    auto& settings = settingsWindow_;
    if (settings.ring) settings.ring->held = false;
    settings.ringPress.reset();
    settings.ringKey = 0;
    settings.ringKeyActs = false;
}

// ---------------------------------------------------------------------------
// Where the ring is

bool App::settingsRingShown() const {
    const auto& settings = settingsWindow_;
    return settings.ring && !settings.dropDown && !settings.spinEdit && !capturingKey() &&
           (!settings.window || GetFocus() == settings.window);
}

PanelRing App::settingsRingMark() const {
    const auto& settings = settingsWindow_;
    if (!settingsRingShown()) return {};
    if (!settings.ring->onPages) {
        return panelRingRound(settings.layout, settings.rows, settings.ring->stop, settings.scale);
    }
    const auto tab = static_cast<std::size_t>(settingsTab_);
    if (tab >= settings.layout.tabs.size()) return {};
    return panelRingInside(settings.layout.tabs[tab], settings.scale, false);
}

// Two keys can come within a frame, the second for what the first showed.
void App::refreshSettingsRing() {
    auto& settings = settingsWindow_;
    if (settings.painting) return;
    RECT client{};
    if (settings.window) {
        GetClientRect(settings.window, &client);
    } else {
        client.right = std::lround(settings.layout.sheet.right());
        client.bottom = std::lround(settings.layout.sheet.bottom());
    }
    if (client.right > 0 && client.bottom > 0) refreshSettingsWindowGeometry(client);
}

// The pane of the video a row is about, or a segment of the Selected video header;
// -1 for none. A video's place on the screen, which the rows say, is
// another video's once one closes or two change places.
int App::settingsRingPane(const PanelRow& row, int part) const {
    const int position = row.id == SettingId::SettingsVideo ? panelRowParam(row, part) : row.video;
    return position >= 0 ? static_cast<int>(paneForPosition(static_cast<std::size_t>(position))) : -1;
}

void App::keepSettingsRingVideo() {
    auto& settings = settingsWindow_;
    if (!settings.ring || settings.ring->onPages || settingsSearching()) return;
    // Only on the pages that show one video's card at a time.
    if (settingsTab_ != SettingsTab::Audio && settingsTab_ != SettingsTab::Subtitles) return;
    auto& ring = *settings.ring;
    if (ring.video < 0 || ring.pane < 0 || !paneLogicallyLoaded(static_cast<std::size_t>(ring.pane))) return;
    const int position = static_cast<int>(positionForPane(static_cast<std::size_t>(ring.pane)));
    if (position == ring.video) return;
    ring.video = position;
    settingsVideo_ = position;
}

void App::swapSettingsRingPanes(int first, int second) {
    const auto swapped = [&](int& pane) {
        if (pane == first) pane = second;
        else if (pane == second) pane = first;
    };
    if (settingsWindow_.ring) swapped(settingsWindow_.ring->pane);
    if (settingsWindow_.ringPress) swapped(settingsWindow_.ringPress->pane);
    if (settingsWindow_.dropDown) swapped(settingsWindow_.dropDown->pane);
}

void App::followSettingsRing() {
    auto& settings = settingsWindow_;
    if (!settings.ring || settings.ring->onPages) return;
    auto& ring = *settings.ring;
    const auto same = [&](const PanelRow& row) {
        if (row.id != ring.id) return false;
        // An offset's and a repeat's label is their video's name, which the
        // server may tell only later: the row is that video's all the same.
        if (row.id != SettingId::PaneOffset && row.id != SettingId::PaneRepeat && row.label != ring.label) return false;
        if (row.id == SettingId::SettingsVideo) return true;
        if (row.video >= 0) {
            // Still its video while the graphics device is made anew, when
            // no pane has a source for a moment.
            return ring.pane >= 0 && settingsRingPane(row, -1) == ring.pane &&
                   paneLogicallyLoaded(static_cast<std::size_t>(ring.pane));
        }
        // A result's param is only its place among them.
        return ring.pane < 0 && (row.id == SettingId::SettingsSearchResult || row.param == ring.param);
    };
    // Where it was first: two results may read the same.
    const int count = static_cast<int>(settings.rows.size());
    int found = ring.stop.row >= 0 && ring.stop.row < count && same(settings.rows[static_cast<std::size_t>(ring.stop.row)])
        ? ring.stop.row : -1;
    for (int i = 0; i < count && found < 0; ++i) {
        if (same(settings.rows[static_cast<std::size_t>(i)])) found = i;
    }
    PanelRingStop stop = ring.stop;
    bool moved = false;
    if (found >= 0) {
        const PanelRow& row = settings.rows[static_cast<std::size_t>(found)];
        const int parts = panelRingParts(row);
        stop.row = found;
        if (stop.part < 0) {
            stop.part = panelRingFirstPart(row);
        } else if (row.id == SettingId::SettingsVideo && settingsRingPane(row, stop.part) != ring.pane) {
            // Its video's segment, wherever that is now.
            int part = 0;
            while (part < parts && settingsRingPane(row, part) != ring.pane) ++part;
            moved = part == parts;
            stop.part = moved ? std::min(stop.part, std::max(0, parts - 1)) : part;
        } else {
            stop.part = std::min(stop.part, std::max(0, parts - 1));
        }
        // The header's switch goes once one video is left.
        if (row.id == SettingId::SettingsVideo && parts == 0) found = -1;
    }
    if (found < 0) {
        const auto nearest = ring.stop.row >= 0 ? panelRingNear(settings.rows, ring.stop.row) : std::nullopt;
        settings.ringPress.reset();
        settings.ringKeyActs = false;
        if (!nearest) {
            settings.ring = SettingsWindow::Ring{};
            return;
        }
        stop = *nearest;
    }
    if (moved) {
        settings.ringPress.reset();
        settings.ringKeyActs = false;
    }
    const bool held = found >= 0 && !moved && ring.held;
    settings.ring = settingsRingAt(stop);
    settings.ring->held = held;
}

App::SettingsWindow::Ring App::settingsRingAt(const PanelRingStop& stop) const {
    const PanelRow& row = settingsWindow_.rows[static_cast<std::size_t>(stop.row)];
    return {false, row.id, row.param, row.label, settingsRingPane(row, stop.part), row.video, stop, false};
}

void App::ringOnSettingsPages() {
    blurSettingsSearch();
    settingsWindow_.ringPress.reset();
    settingsWindow_.ring = SettingsWindow::Ring{};
}

void App::ringOnSettingsStop(const PanelRingStop& stop) {
    auto& settings = settingsWindow_;
    if (stop.row < 0 || static_cast<std::size_t>(stop.row) >= settings.rows.size()) return;
    blurSettingsSearch();
    settings.ringPress.reset();
    settings.ring = settingsRingAt(stop);
    showSettingsRing();
}

// A setting the search led to, greyed or not: the ring is on it once its
// page's rows are built (followSettingsRing), which revealSettingsResult
// scrolls to it. The buttons over the Keys tab's list are not the ring's.
void App::ringOnSettingsResult(const SettingsWindow::SearchResult& target) {
    if (target.id == SettingId::ShortcutCommand) {
        ringOnSettingsPages();
        return;
    }
    SettingsWindow::Ring ring;
    ring.onPages = false;
    ring.id = target.id;
    ring.param = target.param;
    ring.label = target.label;
    if (target.video >= 0) {
        ring.pane = static_cast<int>(paneForPosition(static_cast<std::size_t>(target.video)));
        ring.video = target.video;
    }
    ring.stop = {-1, -1};
    settingsWindow_.ringPress.reset();
    settingsWindow_.ring = std::move(ring);
}

// The search box has the typing, and no ring: its outline says so.
void App::ringOnSettingsSearch() {
    settingsWindow_.ring.reset();
    settingsWindow_.ringPress.reset();
    focusSettingsSearch(-1.0F);
}

void App::showSettingsRing() {
    auto& settings = settingsWindow_;
    if (!settings.ring || settings.ring->onPages) return;
    settingsScroll() = panelRingScroll(settings.layout, settings.rows, settings.ring->stop.row, settings.scale);
}

void App::enterSettingsPage() {
    auto& settings = settingsWindow_;
    if (const auto first = panelRingFirstInView(settings.layout, settings.rows)) {
        ringOnSettingsStop(*first);
    } else if (settingsSearching()) {
        // A search that found nothing: the page named, in its place.
        clearSettingsSearch(true);
    }
}

// ---------------------------------------------------------------------------
// Along the controls

// `round`: Tab goes on from either end, to the search box and the page
// names; the arrows stop there, but from the first result Up is back to
// what was typed.
void App::stepSettingsRing(int direction, bool round) {
    auto& settings = settingsWindow_;
    if (const auto next = panelRingStep(settings.rows, settings.ring->stop, direction)) {
        ringOnSettingsStop(*next);
    } else if (round ? direction > 0 : direction < 0 && settingsSearching()) {
        ringOnSettingsSearch();
    } else if (round) {
        ringOnSettingsPages();
    }
}

// Left and Right go along a row without choosing anything: some choices
// open every video or the sound output again. Only a slider and a number
// change, a step at a time.
void App::settingsRingSideways(int direction) {
    auto& settings = settingsWindow_;
    const PanelRingStop stop = settings.ring->stop;
    if (stop.row < 0 || static_cast<std::size_t>(stop.row) >= settings.rows.size()) return;
    // A copy: what it does can build the rows again.
    const PanelRow row = settings.rows[static_cast<std::size_t>(stop.row)];
    if (!row.enabled || stop.trailing) return;
    if (row.kind == PanelRowKind::Slider) {
        applyPanelSlider(row, row.slider01 + static_cast<float>(direction) * settingsRingSliderStep(row));
        scheduleAppSettingsSave();
        updateTitle();
        return;
    }
    if (row.spinBox) {
        // Its arrows, as they step at a press.
        activateSettingsHit({PanelHitKind::Button, stop.row, direction > 0 ? 0 : 1});
        return;
    }
    const int part = panelRingStepPart(row, stop.part, direction);
    if (part == stop.part) return;
    // From a band held to the one beside it, held as well.
    const bool held = settings.ring->held;
    ringOnSettingsStop({stop.row, part});
    settings.ring->held = held;
}

// Half a decibel up or down, as its rail goes by.
void App::settingsRingBandStep(int direction) {
    auto& settings = settingsWindow_;
    const PanelRingStop stop = settings.ring->stop;
    if (stop.row < 0 || static_cast<std::size_t>(stop.row) >= settings.rows.size()) return;
    const PanelRow row = settings.rows[static_cast<std::size_t>(stop.row)];
    if (stop.part < 0 || static_cast<std::size_t>(stop.part) >= row.levels.size()) return;
    constexpr float step = 0.5F / (2.0F * kEqualizerRange);
    applyPanelSlider(row, row.levels[static_cast<std::size_t>(stop.part)] + static_cast<float>(direction) * step, stop.part);
    scheduleAppSettingsSave();
}

// The volumes as their keys (stepVolume), the subtitles' size and height by
// the steps their sliders have, a colour by 1, Vibrance+ by a hundredth of
// its range.
float App::settingsRingSliderStep(const PanelRow& row) const {
    switch (row.id) {
    case SettingId::MasterVolume: return 0.05F / maxMasterVolume();
    case SettingId::PaneVolume: return 0.05F;
    case SettingId::SubtitleSize: return 0.05F / (kSubtitleSizeMaximum - kSubtitleSizeMinimum);
    case SettingId::SubtitlePosition: return 0.01F / kSubtitlePositionMaximum;
    case SettingId::VideoColor:
        return row.param >= 0 && row.param < kVideoColorControlCount
            ? 0.5F / static_cast<float>(videoColorControlRange(static_cast<VideoColorControl>(row.param))) : 0.0F;
    default: return 0.01F;
    }
}

}  // namespace quaddeck
