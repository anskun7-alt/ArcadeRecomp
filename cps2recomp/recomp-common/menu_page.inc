// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp's own look of the tabbed menu (Menu::DrawPage), included by menu.cpp: the launcher's Settings page, over the
// game. The game's name and the commands at the top, the tabs as categories at the left, the rows with their switches and
// choices, what the row chosen does under them, and the buttons. While a controller is used the tabs are in one row over the
// rows instead, between the two buttons that go through them, as over the launcher's games. Neo Geo and console games have the
// same (neogeo-launcher/src/neoui.cpp, Menu::draw_game and draw_page): a change of a size or colour here belongs there as well.
// One page for every screen, with two measures for everything: S(a, b) is a of the launcher's points, or b of the few dots
// of an arcade monitor (m_compact: the board's own 224 or 240 lines), where the letters are as high as the board's own, all
// of them the heavier ones, and nothing stands at the edges, which such a monitor hides. Without a font of the host's the
// menu is DrawTabbed's own.

void Menu::DrawPage(uint32_t *pixels, int width, int height) const {
    m_hits.clear();
    const Canvas canvas{pixels, width, height};
    const Look look = WindowLook(width, height);
    const bool tiny = m_compact;
    const float u = tiny ? std::max(1.0f, std::floor(std::min(width, height) / 224.0f)) : std::max(std::min(height / 720.0f, width / 860.0f), 0.5f);
    const auto S = [=](float normal, float few) { return (tiny ? few : normal) * u; };
    const auto R = [=](float normal, float few) { return std::round((tiny ? few : normal) * u); };
    // (letters by the launcher's sizes; a capital is 0.6 of one. Few dots: a capital has 7 of them, a heading's 8)
    const auto dot = [=](float size) { return tiny ? u * (size > 17 ? 1.15f : 1.0f) : std::max(size * u * 0.88f, 9.5f) / 10; };
    const auto middle = [](float y, float h, float d) { return std::round(y + (h - 7 * d) / 2); };
    const MenuFont *const heavier = m_font->Bold(), *const usual = tiny ? heavier : m_font;
    const Type type{canvas, usual}, bold{canvas, heavier};
    const float hair = std::max(1.0f, std::round(u)), title = dot(19), head = dot(18), arrow = dot(17), body = dot(16), strong = dot(14), small = dot(13.5f);
    const Color rail = look.strip, active = look.focusFill, field{8, 16, 12, 255}, white{255, 255, 255, 255};

    // The categories: their names, on how many rows of each something is changed, and how wide each is as a tab
    const bool tabsOver = m_pad && !m_tabsShown.empty();
    const auto countW = [&](const std::string &count) { return std::round(std::max(type.Width(count, small) + S(12, 5), S(22, 9))); };
    std::vector<std::string> names, counts;
    std::vector<float> wide;
    const float tabGap = S(18, 6), capH = R(19, 10), capGap = S(8, 3);
    float need = 0;
    for (const int at : m_tabsShown) {
        const MenuTab &tab = m_config.tabs[static_cast<size_t>(at)];
        int changes = 0;
        bool counted = false;
        for (size_t f = 0; f < m_config.features.size(); f++) {
            const std::string &category = m_config.features[f].category;
            bool inside = false;
            for (const std::string &page : tab.pages) {
                inside = inside || category == page || Parent(category) == page || Parent(Parent(category)) == page;
            }
            counted = counted || inside;
            changes += inside && Changed(f);
        }
        names.push_back(Tr(tab.name));
        counts.push_back(changes ? std::to_string(changes) : "");
        const float name = bold.Width(names.back(), strong) + S(11, 4);
        wide.push_back(name + (changes ? S(4, 2) + countW(counts.back()) : 0));
        need += name + (counted ? S(4, 2) + countW("0") : 0) + (need > 0 ? tabGap : 0); // (a count that comes later finds its place)
    }
    if (tabsOver) {
        need += m_pad->Width(m_font, m_pad->Name(MenuPad::Previous), capH) + m_pad->Width(m_font, m_pad->Name(MenuPad::Next), capH) + 2 * capGap + S(40, 0);
    }

    // Docked at the left, from top to bottom, all edges straight; on a wide screen the game stays in sight beside it, more of it
    // where the categories are not at the left
    const float widest = tabsOver ? std::clamp(need, 780 * u, 960 * u) : 960 * u;
    const float pw = tiny ? static_cast<float>(width) : std::round(std::min(static_cast<float>(width), widest)), ph = static_cast<float>(height), px = 0, py = 0;
    const float in = S(0, 12), over = S(0, 7), right = px + pw - in, bottom = py + ph - over; // (what a monitor may hide)
    m_panelLeft = px, m_panelRight = px + pw, m_panelTop = py, m_panelBottom = py + ph; // (a click beside it: back to the game)
    canvas.Fill(0, 0, static_cast<float>(width), static_cast<float>(height), look.shade);
    canvas.Fill(px, py, pw, ph, {look.panel.r, look.panel.g, look.panel.b, 255});
    canvas.Fill(px + pw, py, hair, ph, look.line);

    // The buttons and what they do: a controller's as they look while one is used, or the keys by their names
    struct Keys {
        std::vector<MenuPad::Button> buttons;
        const char *does;
    };
    const auto keys = [&](float x, float y, float h, float room, const std::vector<Keys> &line) {
        const float size = R(21, 10), limit = x + room;
        bool first = true;
        for (const Keys &key : line) {
            float w = 0;
            for (const MenuPad::Button button : key.buttons) {
                w += m_pad ? m_pad->Width(m_font, m_pad->Name(button), size) + S(4, 2) : 0;
            }
            std::string said = m_pad ? Tr(key.does) : ButtonName(key.buttons.front()) + ": " + Tr(key.does);
            if (x + w + type.Width(said, small) > limit) {
                if (!first || !m_pad) {
                    return;
                }
                said.clear(); // (no room for more than the buttons)
            }
            first = false;
            for (size_t i = 0; m_pad && i < key.buttons.size(); i++) {
                const std::string name = m_pad->Name(key.buttons[i]);
                m_pad->Draw(pixels, width, height, m_font, x, std::round(y + (h - size) / 2), size, name);
                x += m_pad->Width(m_font, name, size) + S(4, 2);
            }
            type.Draw(x, middle(y, h, small), small, look.dim, said);
            x += type.Width(said, small) + S(16, 8);
        }
    };

    // The categories at the left, as wide as the longest of their names needs; a stood-up monitor has no room for them there:
    // the one shown is then over its rows. There, and where they are tabs, Left and Right go through them (m_across)
    float railW = 0;
    if (!m_tabsShown.empty() && !tabsOver && !(tiny && pw < 300 * u)) {
        float longest = 0;
        for (const std::string &name : names) {
            longest = std::max(longest, bold.Width(name, body));
        }
        railW = tiny ? std::round(std::clamp(in + longest + 20 * u, 80 * u, 112 * u)) : std::round(180 * u);
    }
    m_across = railW == 0 && !m_tabsShown.empty();
    const float side = railW > 0 ? px + railW + hair : px, from = railW > 0 ? side : px + in;
    const float cx = from + (railW > 0 ? S(20, 6) : S(20, 0)), cw = right - cx - S(20, 5);

    // The top: the game's name, and under it the commands as one bar, without gaps
    const float barH = R(58, 22), itemH = R(44, 14), itemY = py + barH + hair, nameY = py + over, nameH = barH - over;
    std::vector<std::string> labels(m_bar.size());
    std::vector<float> share(m_bar.size(), 0);
    float shares = 0;
    for (size_t i = 1; i < m_bar.size(); i++) {
        const BarItem &item = m_bar[i];
        std::string &label = labels[i];
        switch (item.kind) {
        case kRowResume: label = Tr("Resume"); break;
        case kRowSave: label = Tr("Save"); break;
        case kRowLoad: label = Tr("Load"); break;
        case kRowSlot: label = std::string(Tr("Slot")) + " " + std::to_string(m_slot); break;
        case kRowReset: label = Tr("Reset"); break;
        case kRowQuit: label = Tr("Quit"); break;
        case kRowMute: label = Tr(m_config.muted() ? "Sound off" : "Sound on"); break;
        case kRowSpeed: label = std::string(Tr("Speed")) + " " + Tr(m_config.speeds[static_cast<size_t>(m_speed)]); break;
        case kRowAction: label = Tr(m_first[item.index].title); break;
        default: break;
        }
        share[i] = tiny ? bold.Width(label, strong) + (item.kind == kRowSlot ? 20 : 0) * u : item.kind == kRowSlot ? 1.4f : 1.0f;
        shares += share[i];
    }
    if (tiny && m_bar.size() > 1) { // (few dots: each as wide as its word, and what is left shared out)
        const float spare = std::max(0.0f, right - from - shares) / static_cast<float>(m_bar.size() - 1);
        shares = 0;
        for (size_t i = 1; i < share.size(); i++) {
            share[i] += spare;
            shares += share[i];
        }
    }
    float reached = 0;
    for (int i = 1; i < static_cast<int>(m_bar.size()); i++) {
        const BarItem &item = m_bar[static_cast<size_t>(i)];
        const bool slot = item.kind == kRowSlot, primary = item.kind == kRowResume, focused = m_zone == kZoneBar && m_barAt == i, armed = m_armed == i;
        const bool last = i + 1 == static_cast<int>(m_bar.size());
        const float x = from + std::round((right - from) * reached / shares);
        reached += share[static_cast<size_t>(i)];
        const float w = from + std::round((right - from) * reached / shares) - x;
        const float left = i == 1 ? side : x, wide = (last ? px + pw : x + w) - left; // (its colour up to the edges)
        canvas.Fill(left, itemY, wide, itemH, armed ? look.dangerFill : primary ? look.accent : focused && (!slot || m_slotEdit) ? active : slot ? field : rail);
        if (i > 1) {
            canvas.Fill(x, itemY, hair, itemH, look.line);
        }
        if (focused) {
            canvas.Fill(left, itemY + itemH - R(3, 2), wide, R(3, 2), primary || armed ? white : look.accent);
        }
        const std::string fit = bold.Fit(labels[static_cast<size_t>(i)], strong, w - (slot ? S(44, 18) : S(12, 2)));
        bold.Draw(std::round(x + (w - bold.Width(fit, strong)) / 2), middle(itemY, itemH, strong), strong, armed ? white : primary ? look.onAccent : look.textColor, fit);
        m_hits.push_back({kHitBar, i, left, itemY, wide, itemH});
        if (slot) {
            const Color ink = focused && m_slotEdit ? look.accent : look.dim;
            bold.Draw(x + S(14, 4), middle(itemY, itemH, strong), strong, ink, "<");
            bold.Draw(x + w - S(14, 3) - bold.Width(">", strong), middle(itemY, itemH, strong), strong, ink, ">");
            m_hits.push_back({kHitSlotPrev, i, x, itemY, S(32, 12), itemH});
            m_hits.push_back({kHitSlotNext, i, x + w - S(32, 12), itemY, S(32, 12), itemH});
        }
    }
    canvas.Fill(side, itemY + itemH, px + pw - side, hair, look.line);

    // The categories, under AG Menu: the launcher's slanted AG and the word, as over every other game
    float top = itemY + itemH + hair, nameX = cx;
    const float mark = S(0.74f, 0.42f), markY = std::round(nameY + (nameH - 27 * mark) / 2);
    const auto counted = [&](const std::string &count, float x, float y, float h, Color back) { // (its right end at x)
        const float w = countW(count), bh = R(20, 9), by = std::round(y + (h - bh) / 2);
        canvas.Fill(std::round(x - w), by, w, bh, back);
        type.Draw(std::round(std::round(x - w) + (w - type.Width(count, small)) / 2), middle(by, bh, small), small, look.textColor, count);
    };
    canvas.Fill(px, py + barH, pw, hair, look.line);
    if (railW > 0) {
        canvas.Fill(px, py, railW, ph, rail);
        canvas.Fill(px, py + barH, railW, hair, look.line);
        canvas.Fill(px + railW, py, hair, ph, look.line);
        menu_look::AgMark(canvas, px + in + S(18, 0), markY, mark, look.accent);
        bold.Draw(px + in + S(62, 25), middle(nameY, nameH, body), body, look.textColor, Tr("Menu"));
        const float step = std::floor(std::min(S(45, 15), (bottom - itemY) / static_cast<float>(m_tabsShown.size())));
        for (size_t i = 0; i < m_tabsShown.size(); i++) {
            const bool shown = static_cast<int>(i) == m_tab;
            const float x = px, y = itemY + static_cast<float>(i) * step, w = railW;
            if (shown) {
                canvas.Fill(x, y, w, step, active);
            }
            canvas.Fill(x, y + step - hair, w, hair, look.line);
            if (shown) {
                canvas.Fill(x + S(0, 8), y, m_zone == kZoneTabs ? R(6, 4) : R(3, 2), step, look.accent);
            }
            float room = w - in - S(30, 7);
            if (!counts[i].empty()) {
                counted(counts[i], x + w - S(8, 2), y, step, shown ? rail : active);
                room -= countW(counts[i]);
            }
            const Type &hand = shown ? bold : type;
            hand.Draw(x + in + S(18, 5), middle(y, step - S(0, 1), body), body, shown ? look.textColor : look.dim, hand.Fit(names[i], body, room));
            m_hits.push_back({kHitTab, static_cast<int>(i), x, y, w, step});
        }
    } else {
        menu_look::AgMark(canvas, nameX, markY, mark, look.accent);
        nameX += 47 * mark + S(8, 6);
        if (!tiny) {
            bold.Draw(nameX, middle(nameY, nameH, body), body, look.textColor, Tr("Menu"));
            nameX = std::round(nameX + bold.Width(Tr("Menu"), body) + 16 * u);
            canvas.Fill(nameX, py + R(18, 0), hair, barH - 2 * R(18, 0), look.line);
            nameX += hair + 16 * u;
        }
    }
    bold.Draw(nameX, middle(nameY, nameH, title), title, look.textColor, bold.Fit(m_config.title.empty() && tiny ? Tr("Menu") : m_config.title, title, right - nameX - S(20, 0)));

    // The categories as tabs, between the two buttons that go through them (as over the launcher's games: arcade_look.cpp, tab_row)
    if (tabsOver) {
        const float h = R(43, 14) + hair, line = R(3, 2), capY = std::round(top + (h - line - capH) / 2), dots = bold.Width("...", strong);
        const std::string before = m_pad->Name(MenuPad::Previous), after = m_pad->Name(MenuPad::Next);
        const float beforeW = m_pad->Width(m_font, before, capH), afterW = m_pad->Width(m_font, after, capH);
        const TabRow row = TabRow::Fit(wide, m_tab, cw - beforeW - afterW - 2 * capGap, tabGap, S(9, 3), dots);
        float x = cx;
        const auto leftOut = [&] {
            bold.Draw(std::round(x), middle(top, h - line, strong), strong, look.dim, "...");
            x += dots + row.gap;
        };
        canvas.Fill(px, top + h - hair, pw, hair, look.line);
        m_pad->Draw(pixels, width, height, m_font, x, capY, capH, before);
        m_hits.push_back({kHitTabPrev, 0, x, top, beforeW, h});
        x += beforeW + capGap;
        if (row.first > 0) {
            leftOut();
        }
        for (int i = row.first; i < row.end; i++) {
            const size_t at = static_cast<size_t>(i);
            const bool shown = i == m_tab;
            const float from = std::round(x), w = std::round(x + wide[at]) - from, nameW = bold.Width(names[at], strong);
            if (shown && m_zone == kZoneTabs) {
                canvas.Fill(from, top, w, h - hair, active);
            }
            const Type &hand = shown ? bold : type;
            hand.Draw(std::round(from + S(5.5f, 2) + (nameW - hand.Width(names[at], strong)) / 2), middle(top, h - line, strong), strong, shown ? look.textColor : look.dim, names[at]);
            if (!counts[at].empty()) {
                counted(counts[at], from + w - S(2, 1), top, h - line, shown && m_zone == kZoneTabs ? rail : active);
            }
            if (shown) {
                canvas.Fill(from, top + h - line, w, line, look.accent);
            }
            m_hits.push_back({kHitTab, i, from, top, w, h});
            x += wide[at] + row.gap;
        }
        if (row.end < static_cast<int>(names.size())) {
            leftOut();
        }
        x = std::round(x - row.gap + capGap);
        m_pad->Draw(pixels, width, height, m_font, x, capY, capH, after);
        m_hits.push_back({kHitTabNext, 0, x, top, afterW, h});
        top += h;
    }

    // What the thing chosen is
    std::string chosenTitle, value, said;
    int valueKind = kValuePlain;
    const std::string tabName = m_tabsShown.empty() ? "" : Tr(m_config.tabs[static_cast<size_t>(Tab())].name);
    if (m_zone == kZoneBar && !m_bar.empty()) {
        const BarItem &item = m_bar[static_cast<size_t>(std::clamp(m_barAt, 0, static_cast<int>(m_bar.size()) - 1))];
        Describe({item.kind, item.index, ""}, chosenTitle, value, valueKind, said);
        if (item.kind == kRowSlot) {
            said = m_slotEdit ? Tr("Left/Right: the slot before or the next. Any other button: done.")
                              : i18n::TrFormat("The slot Save state and Load state use. {}, then Left/Right: another.", {ButtonName(MenuPad::Confirm)});
        } else if (item.kind == kRowBack) {
            said = Tr("Back to the page before.");
        }
    } else if (m_zone == kZoneRows && !m_rows.empty()) {
        const Row &row = m_rows[static_cast<size_t>(std::clamp(m_selected, 0, static_cast<int>(m_rows.size()) - 1))];
        Describe(row, chosenTitle, value, valueKind, said);
        if (row.kind == kRowFeature && !m_config.features[row.index].choices.empty() && Changed(row.index)) {
            const std::vector<std::string> &names = m_config.features[row.index].choices;
            const int first = FeatureDefault(row.index);
            if (first >= 0 && first < static_cast<int>(names.size())) {
                std::string word = Tr("default");
                word[0] = static_cast<char>(toupper(static_cast<unsigned char>(word[0])));
                said += (said.empty() ? "" : " ") + word + ": " + Tr(names[static_cast<size_t>(first)]) + ".";
            }
        }
    }
    const bool noted = !m_note.empty();
    if (noted) {
        said = Tr(m_note);
    }
    const float indent = noted ? S(12, 6) : 0;
    const std::vector<std::string> lines = type.Wrap(said, small, cw - indent);
    const float lineH = S(19, 10), hintY = std::round(bottom - S(34, 12));
    const float shownLines = std::clamp(static_cast<float>(lines.size()), 3.0f, tiny ? 7.0f : 6.0f), footY = std::round(bottom - S(48, 18) - shownLines * lineH); // (its last line stays clear of the buttons under it)

    // The page's heading, and Back on a page under another (under the tabs only there: the tab says what its own page is)
    std::string path = tabName;
    if (m_confirm) {
        path = Tr("Reset all options: are you sure?");
    } else if (!m_page.empty()) {
        path = Tr(m_page);
        for (std::string at = Parent(m_page); !at.empty() && !InTab(at); at = Parent(at)) {
            path = std::string(Tr(at)) + " / " + path;
        }
        path = tabName.empty() ? path : tabName + " / " + path;
    }
    const bool untitled = tabsOver && m_page.empty() && !m_confirm;
    const float headH = untitled ? R(12, 4) : R(56, 15);
    float pathX = cx, pathW = cw;
    if (!m_page.empty() && !m_bar.empty() && m_bar.front().kind == kRowBack) {
        const std::string back = Tr("Back");
        const float w = std::round(std::max(bold.Width(back, strong) + S(32, 10), S(70, 30))), h = R(32, 11), x = cx + cw - w, y = std::round(top + S(12, 2));
        const bool focused = m_zone == kZoneBar && m_barAt == 0;
        canvas.Fill(x, y, w, h, focused ? look.accent : Color{128, 148, 137, 210});
        canvas.Fill(x + hair, y + hair, w - 2 * hair, h - 2 * hair, focused ? active : rail);
        bold.Draw(std::round(x + (w - bold.Width(back, strong)) / 2), middle(y, h, strong), strong, look.textColor, back);
        m_hits.push_back({kHitBar, 0, x, y, w, h});
        pathW -= w + S(16, 6);
    } else if (m_across && !tabsOver && !m_confirm) {
        // (which category this is, and the ones beside it)
        const bool focused = m_zone == kZoneTabs;
        const std::string place = std::to_string(m_tab + 1) + " / " + std::to_string(m_tabsShown.size());
        const float placeW = type.Width(place, small);
        if (focused) {
            canvas.Fill(cx, top, cw, headH - hair, active);
            canvas.Fill(cx, top + headH - hair - R(3, 2), cw, R(3, 2), look.accent);
        }
        type.Draw(cx + cw - placeW - S(14, 14), middle(top, headH, small), small, look.dim, place);
        bold.Draw(cx + S(4, 3), middle(top, headH, strong), strong, look.dim, "<");
        bold.Draw(cx + cw - S(4, 3) - bold.Width(">", strong), middle(top, headH, strong), strong, look.dim, ">");
        m_hits.push_back({kHitTabPrev, 0, cx, top, cw / 2, headH});
        m_hits.push_back({kHitTabNext, 0, cx + cw / 2, top, cw / 2, headH});
        pathX += S(24, 14);
        pathW -= S(24, 14) + placeW + S(24, 18);
    }
    if (!untitled) {
        bold.Draw(pathX, middle(top, headH, head), head, m_confirm ? look.danger : look.textColor, bold.Fit(path, head, pathW));
    }

    // The rows, in a window of their own: moved by the wheel, or as far as the row chosen needs
    const float listTop = std::round(top + headH), listH = std::floor(footY - S(6, 2) - listTop), rowH = R(44, 13), rowFill = rowH - R(5, 1), groupH = R(42, 13);
    const int count = static_cast<int>(m_rows.size());
    const auto headed = [&](int i) {
        const std::string &heading = m_rows[static_cast<size_t>(i)].heading;
        return !heading.empty() && !(i == 0 && tabName == Tr(heading));
    };
    float total = 0, chosenTop = 0;
    for (int i = 0; i < count; i++) {
        const float start = total;
        total += (headed(i) ? groupH : 0) + rowH;
        if (i == m_selected) {
            chosenTop = i == 0 ? 0 : start;
        }
    }
    const std::string page = std::to_string(m_tab) + "|" + m_page + (m_confirm ? "?" : "");
    if (page != m_scrollKey) {
        m_scrollKey = page;
        m_scroll = 0;
        m_seenRow = -1;
    }
    if (m_seenRow != m_selected) {
        m_seenRow = m_selected;
        const float under = chosenTop + rowH + (m_selected >= 0 && m_selected < count && headed(m_selected) ? groupH : 0);
        m_scroll = std::min(m_scroll, chosenTop / u);
        m_scroll = std::max(m_scroll, (under - listH) / u);
    }
    m_scroll = std::clamp(m_scroll, 0.0f, std::max(0.0f, (total - listH) / u)); // (in units, so that it stays when the size changes)
    if (listH < rowH) {
        return;
    }
    const Canvas list{pixels + static_cast<size_t>(listTop) * width, width, static_cast<int>(listH)};
    const Type plain{list, usual}, heavy{list, heavier};
    const auto hit = [&](int what, int index, float x, float y, float w, float h) {
        const float start = std::max(y, 0.0f), to = std::min(y + h, listH);
        if (to > start) {
            m_hits.push_back({what, index, x, listTop + start, w, to - start});
        }
    };
    float y = -std::round(m_scroll * u);
    for (int i = 0; i < count; i++) {
        const Row &row = m_rows[static_cast<size_t>(i)];
        if (headed(i)) {
            if (y + groupH > 0 && y < listH) {
                list.Fill(cx, std::round(y + S(15, 3)), R(3, 2), R(16, 7), look.accent);
                heavy.Draw(cx + S(12, 5), middle(y + S(14, 0), S(18, 13), head), head, look.textColor, Tr(row.heading));
            }
            y += groupH;
        }
        const float at = y;
        y += rowH;
        if (at + rowH <= 0 || at >= listH) {
            continue;
        }
        const bool selected = i == m_selected && m_zone == kZoneRows;
        if (selected) {
            list.Fill(cx, at, cw, rowFill, rail);
            list.Fill(cx, at + R(8, 2), R(3, 2), rowFill - 2 * R(8, 2), look.accent);
        }
        list.Fill(cx, at + rowH - std::max(hair, R(4, 1)), cw, hair, look.line);
        hit(kHitRow, i, cx, at, cw, rowH);
        std::string name, shown, unused;
        int kind = kValuePlain;
        Describe(row, name, shown, kind, unused);
        const bool feature = row.kind == kRowFeature, changed = feature && Changed(row.index);
        const std::vector<std::string> *names = feature ? &m_config.features[row.index].choices : nullptr;
        const int now = feature && m_config.value ? m_config.value(row.index) : 0;
        const float edge = cx + cw - S(16, 3), boxH = R(30, 10), by = std::round(at + (rowFill - boxH) / 2);
        float left = edge;
        if ((feature && names->empty()) || row.kind == kRowMute) {
            const bool on = feature ? now != 0 : m_config.muted();
            const float w = R(42, 17), h = R(22, 9), gap = R(3, 2), knobW = R(17, 6), knobH = h - 2 * gap, x = std::round(edge - w), sy = std::round(at + (rowFill - h) / 2);
            list.Fill(x, sy, w, h, on ? look.accent : field);
            list.Fill(on ? x + w - knobW - gap : x + gap, sy + gap, knobW, knobH, on ? white : look.dim);
            const std::string word = Tr(on ? "On" : "Off");
            left = x - S(10, 4) - heavy.Width(word, small);
            heavy.Draw(left, middle(at, rowFill, small), small, look.textColor, word);
            hit(kHitNext, i, left - S(8, 3), at, edge - left + S(16, 5), rowH);
        } else if (feature || row.kind == kRowSpeed || row.kind == kRowSlot || row.kind == kRowFavourites) {
            // (which choices there are to go to; none: a value only shown)
            int offers = feature ? 0 : 2;
            for (int c = 0; feature && c < static_cast<int>(names->size()); c++) {
                offers += c == now || !m_config.offered || m_config.offered(row.index, c);
            }
            float part = 0;
            const bool few = feature && !Favourites(row.index) && names->size() <= 3 && offers == static_cast<int>(names->size()) && offers > 1;
            for (size_t c = 0; few && c < names->size(); c++) {
                part = std::max(part, heavy.Width(Tr((*names)[c]), small) + S(26, 8));
            }
            part = std::round(std::max(part, S(80, 28)));
            if (few && part * static_cast<float>(names->size()) <= cw * 0.5f) {
                left = std::round(edge - part * static_cast<float>(names->size()));
                list.Fill(left, by, part * static_cast<float>(names->size()), boxH, field);
                for (int c = 0; c < static_cast<int>(names->size()); c++) {
                    const float x = left + static_cast<float>(c) * part, rim = R(2, 0);
                    const std::string word = Tr((*names)[static_cast<size_t>(c)]);
                    if (c == now) {
                        list.Fill(x + rim, by + rim, part - 2 * rim, boxH - 2 * rim, look.accent);
                    }
                    heavy.Draw(std::round(x + (part - heavy.Width(word, small)) / 2), middle(by, boxH, small), small, c == now ? look.onAccent : look.textColor, word);
                    hit(kHitSegment, i * 16 + c, x, at, part, rowH);
                }
            } else if (offers < 2) {
                shown = plain.Fit(shown, small, cw * 0.5f);
                left = edge - plain.Width(shown, small);
                plain.Draw(left, middle(at, rowFill, small), small, look.dim, shown);
            } else {
                const float w = std::round(std::min(std::max(heavy.Width(shown, small) + S(72, 26), std::min(S(236, 92), cw * 0.46f)), cw * 0.55f));
                left = std::round(edge - w);
                list.Fill(left, by, w, boxH, field);
                shown = heavy.Fit(shown, small, w - S(60, 22));
                heavy.Draw(std::round(left + (w - heavy.Width(shown, small)) / 2), middle(by, boxH, small), small, look.textColor, shown);
                heavy.Draw(left + S(11, 4), middle(by, boxH, arrow), arrow, look.textColor, "<");
                heavy.Draw(left + w - S(11, 4) - heavy.Width(">", arrow), middle(by, boxH, arrow), arrow, look.textColor, ">");
                hit(kHitPrev, i, left, at, S(34, 14), rowH);
                hit(kHitNext, i, left + w - S(34, 14), at, S(34, 14), rowH);
            }
        } else if (row.kind == kRowPage) {
            left = edge - heavy.Width(">", body);
            heavy.Draw(left, middle(at, rowFill, body), body, look.dim, ">");
            if (const int changes = PageChanges(row.page)) {
                const std::string word = i18n::TrFormat("{} changed", {std::to_string(changes)});
                left -= S(14, 6) + plain.Width(word, small);
                plain.Draw(left, middle(at, rowFill, small), small, look.dim, word);
            }
        } else if (!shown.empty()) {
            shown = plain.Fit(shown, small, cw * 0.5f);
            left = edge - plain.Width(shown, small);
            plain.Draw(left, middle(at, rowFill, small), small, look.dim, shown);
        }
        if (const std::string key = feature && m_config.hotkey ? m_config.hotkey(row.index) : ""; !key.empty()) {
            const float w = std::round(plain.Width(key, small) + S(14, 5)), h = R(22, 9), ky = std::round(at + (rowFill - h) / 2);
            left = std::round(left - S(12, 4) - w);
            list.Fill(left, ky, w, h, active);
            plain.Draw(left + S(7, 2), middle(ky, h, small), small, look.dim, key);
        }
        const bool danger = row.kind == kRowResetOptions || row.kind == kRowQuit || row.kind == kRowYes || row.kind == kRowRestart || row.kind == kRowShutdown;
        const Type &hand = selected ? heavy : plain;
        const std::string fit = hand.Fit(name, body, left - cx - S(36, 12));
        hand.Draw(cx + S(13, 5), middle(at, rowFill, body), body, danger ? look.danger : look.textColor, fit);
        if (changed) {
            list.Fill(std::round(cx + S(21, 9) + hand.Width(fit, body)), std::round(at + rowFill / 2 - S(3, 1.5f)), R(6, 3), R(6, 3), look.accent);
        }
    }
    if (total > listH) {
        const float x = cx + cw + S(5, 2), w = R(5, 2), held = std::max(listH * listH / total, S(28, 12));
        list.Fill(x, 0, w, listH, field);
        list.Fill(x, std::round((listH - held) * m_scroll * u / (total - listH)), w, held, look.dim);
        m_hits.push_back({kHitTrack, static_cast<int>((total - listH) / u), x - S(4, 2), listTop, w + S(12, 6), listH});
    }

    // Under them: what the row does (more of it than there is room for goes by, a line after the other), and the buttons
    canvas.Fill(cx, footY, cw, hair, look.line);
    if (noted) {
        canvas.Fill(cx, std::round(footY + S(11, 4)), R(3, 2), R(16, 7), look.accent);
    }
    if (said != m_said) {
        m_said = said;
        m_scrollFrom = std::chrono::steady_clock::now();
    }
    m_moves = static_cast<float>(lines.size()) > shownLines;
    const double since = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_scrollFrom).count();
    if (m_moves) {
        type.DrawScrolledLines(cx + indent, std::round(footY + S(13, 5)), cw - indent, shownLines * lineH - S(2, 1), small, lineH, noted ? look.textColor : look.dim, lines, since);
    }
    for (size_t l = 0; !m_moves && l < lines.size(); l++) {
        type.Draw(cx + indent, std::round(footY + S(13, 5) + static_cast<float>(l) * lineH), small, noted ? look.textColor : look.dim, lines[l]);
    }
    const std::string legend = Tr("changed");
    const float legendW = type.Width(legend, small), hintH = S(28, 12);
    std::vector<Keys> hints = {{{MenuPad::Confirm}, m_pad ? "choose" : "select"}, {{MenuPad::Back}, "back"}};
    if (m_config.hotkey && m_zone == kZoneRows && m_selected >= 0 && m_selected < count && m_rows[static_cast<size_t>(m_selected)].kind == kRowFeature) {
        hints.push_back({{MenuPad::Hotkey}, "hotkey"});
    }
    if (m_pad) {
        hints.push_back({{MenuPad::Change}, "change"});
    }
    if (!m_pad && (m_across || !tiny)) {
        hints.insert(hints.begin(), {{MenuPad::Previous, MenuPad::Next}, "category"}); // (a controller's are at the ends of the tabs)
    }
    keys(cx, hintY, hintH, cw - legendW - S(30, 12), hints);
    canvas.Fill(std::round(cx + cw - legendW - S(13, 6)), std::round(hintY + hintH / 2 - S(3, 1.5f)), R(6, 3), R(6, 3), look.accent);
    type.Draw(cx + cw - legendW, middle(hintY, hintH, small), small, look.dim, legend);

    // Asking for a hotkey: a box over the rest
    if (m_listen >= 0 && static_cast<size_t>(m_listen) < m_config.features.size()) {
        canvas.Fill(px, py, pw, ph, Color{4, 8, 6, 200});
        const std::string asked = i18n::TrFormat("Press a key or button for {}", {Tr(m_config.features[static_cast<size_t>(m_listen)].title)});
        const std::string how = Tr("Esc: cancel   Backspace: no hotkey"), note = Tr(m_listenNote);
        const float bw = std::round(std::min(pw - S(40, 30), std::max(bold.Width(asked, head), type.Width(how, small)) + S(72, 24))), bh = std::round(note.empty() ? S(108, 40) : S(134, 52));
        const float bx = std::round(px + (pw - bw) / 2);
        float at = std::round(py + (ph - bh) / 2);
        canvas.Fill(bx - hair, at - hair, bw + 2 * hair, bh + 2 * hair, look.line);
        canvas.Fill(bx, at, bw, bh, look.panel);
        canvas.Fill(bx, at + S(10, 4), R(3, 2), bh - 2 * S(10, 4), look.accent);
        const auto centred = [&](const Type &hand, float d, Color ink, const std::string &s) {
            const std::string fit = hand.Fit(s, d, bw - S(40, 14));
            hand.Draw(std::round(bx + (bw - hand.Width(fit, d)) / 2), std::round(at), d, ink, fit);
        };
        at += S(32, 9);
        centred(bold, head, look.textColor, asked);
        at += S(34, 14);
        if (!note.empty()) {
            centred(type, small, look.danger, note);
            at += S(26, 12);
        }
        centred(type, small, look.dim, how);
    }
}
