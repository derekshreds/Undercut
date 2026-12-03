#include "ParameterBrowser.h"
#include <algorithm>

namespace studio
{
using namespace juce;
namespace
{
const Colour background(0xff15171e), surface(0xff1b1e27), line(0xff353945), accent(0xffb8b1ff),
    textColour(0xfff1f0f5), secondary(0xffb0b3bf), dim(0xff8e94a5);

void drawText(Graphics &g, const String &text, Rectangle<int> bounds, Font font, Colour colour,
              Justification where = Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(font);
    g.drawFittedText(text, bounds, where, 1, .86f);
}

String nameOf(const ParameterInfo &p)
{
    return p.name.isNotEmpty() ? p.name : p.id;
}
} // namespace

ParameterBrowser::ParameterBrowser(String deviceName, std::vector<ParameterInfo> params, Format formatter,
                                   IsBound isBound, Pick picker)
    : device(std::move(deviceName)), parameters(std::move(params)), format(std::move(formatter)),
      bound(std::move(isBound)), onPick(std::move(picker)), list("Device parameters", this)
{
    setName("Parameter automation");
    setOpaque(true);
    setFocusContainerType(FocusContainerType::keyboardFocusContainer);
    for (auto *child :
         std::initializer_list<Component *>{&search, &clear, &all, &mappedOnly, &groups, &list, &action})
        addAndMakeVisible(child);

    search.setName("Search parameters");
    search.setTitle("Search parameters");
    search.setTextToShowWhenEmpty("Search parameters", dim);
    search.setFont(brand::font(15));
    search.setIndents(10, 6);
    search.setColour(TextEditor::backgroundColourId, Colour(0xff101219));
    search.setColour(TextEditor::textColourId, textColour);
    search.setColour(TextEditor::outlineColourId, line);
    search.setColour(TextEditor::focusedOutlineColourId, accent);
    search.setExplicitFocusOrder(1);
    search.setMultiLine(false);
    search.onTextChange = [this] { refilter(); };
    search.navigate = [this](const KeyPress &key) { return navigateSearch(key); };

    clear.setButtonText(String::fromUTF8("×"));
    clear.setTitle("Clear parameter search");
    clear.setTooltip("Clear search");
    clear.setColour(TextButton::buttonColourId, surface);
    clear.onClick = [this] {
        search.clear();
        search.grabKeyboardFocus();
    };
    all.onClick = [this] { setMappedOnly(false); };
    mappedOnly.onClick = [this] { setMappedOnly(true); };
    all.setTooltip("All automatable parameters");
    mappedOnly.setTooltip("Parameters with existing automation lanes");
    groups.setTitle("Parameter group");
    groups.setTooltip("Filter by device parameter group");
    groups.addItem("All groups", 1);

    keywords.reserve(parameters.size());
    for (const auto &item : parameters)
    {
        keywords.push_back(
            (nameOf(item) + " " + item.groupName + " " + item.label + " " + item.id).toLowerCase());
        if (item.groupName.isNotEmpty())
            groupNames.addIfNotAlreadyThere(item.groupName);
    }
    groupNames.sort(true);
    groups.addItemList(groupNames, 2);
    groups.setSelectedId(1, dontSendNotification);
    groups.setVisible(groupNames.size() > 1);
    groups.onChange = [this] { refilter(); };

    list.setTitle("Automatable parameters");
    list.setMultipleSelectionEnabled(false);
    list.setRowHeight(42);
    list.setOutlineThickness(0);
    list.setColour(ListBox::backgroundColourId, background);
    list.setWantsKeyboardFocus(true);
    action.primary = true;
    action.setTooltip("Create or show the selected parameter's automation lane");
    action.onClick = [this] { choose(list.getSelectedRow()); };
    refreshBindings();
    setSize(518, 494);
}

ParameterBrowser::~ParameterBrowser()
{
    list.setModel(nullptr);
}

void ParameterBrowser::parentHierarchyChanged()
{
    if (!firstFocus || !getParentComponent())
        return;
    Component::SafePointer<ParameterBrowser> safe(this);
    MessageManager::callAsync([safe]() {
        if (safe && safe->firstFocus && safe->isShowing() && safe->getPeer() != nullptr)
        {
            safe->firstFocus = false;
            safe->search.grabKeyboardFocus();
        }
    });
}

void ParameterBrowser::refreshBindings()
{
    mapped.assign(parameters.size(), false);
    mappedCount = 0;
    for (size_t i = 0; i < parameters.size(); ++i)
    {
        mapped[i] = bound && bound(parameters[i].id);
        if (mapped[i])
            ++mappedCount;
    }
    mappedOnly.setButtonText("Mapped (" + String(mappedCount) + ")");
    refilter();
}

void ParameterBrowser::setMappedOnly(bool enabled)
{
    onlyMapped = enabled;
    refilter();
}

void ParameterBrowser::refilter()
{
    const auto previous = list.getSelectedRow();
    const int previousIndex = isPositiveAndBelow(previous, int(visible.size())) ? visible[size_t(previous)] : -1;
    StringArray tokens;
    tokens.addTokens(search.getText().trim().toLowerCase(), " \t\n", "");
    tokens.removeEmptyStrings();
    const int group = groups.getSelectedId() - 2;
    visible.clear();
    for (size_t i = 0; i < parameters.size(); ++i)
    {
        if (onlyMapped && !mapped[i])
            continue;
        if (isPositiveAndBelow(group, groupNames.size()) && parameters[i].groupName != groupNames[group])
            continue;
        if (std::all_of(tokens.begin(), tokens.end(),
                        [&](const String &token) { return keywords[i].contains(token); }))
            visible.push_back(int(i));
    }

    clear.setVisible(search.getText().isNotEmpty());
    all.active = !onlyMapped;
    mappedOnly.active = onlyMapped;
    all.repaint();
    mappedOnly.repaint();
    list.updateContent();
    if (visible.empty())
        list.deselectAllRows();
    else
    {
        const auto found = std::find(visible.begin(), visible.end(), previousIndex);
        list.selectRow(found == visible.end() ? 0 : int(found - visible.begin()));
    }
    updateAction();
    resized();
    repaint();
}

String ParameterBrowser::valueOf(const ParameterInfo &p) const
{
    auto value = format ? format(p.id, p.value) : String();
    return value.isNotEmpty() ? value : String(roundToInt(p.value * 100.f)) + " %";
}

void ParameterBrowser::updateAction()
{
    int row = list.getSelectedRow();
    bool valid = isPositiveAndBelow(row, int(visible.size()));
    action.setEnabled(valid);
    const bool exists = valid && mapped[size_t(visible[size_t(row)])];
    action.setButtonText(exists ? "Show lane" : "Add lane");
}

void ParameterBrowser::choose(int row)
{
    if (!isPositiveAndBelow(row, int(visible.size())) || !onPick)
        return;
    const auto parameter = parameters[size_t(visible[size_t(row)])];
    // A host is allowed to close this modeless browser while handling a choice.
    auto callback = onPick;
    auto safe = Component::SafePointer<ParameterBrowser>(this);
    callback(parameter);
    if (safe)
        safe->refreshBindings();
}

bool ParameterBrowser::navigateSearch(const KeyPress &key)
{
    if (key == KeyPress::returnKey)
    {
        choose(list.getSelectedRow());
        return true;
    }
    if (key == KeyPress::escapeKey ||
        (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'f' || key.getKeyCode() == 'F')))
        return keyPressed(key);
    const auto code = key.getKeyCode();
    int direction = 0;
    if (code == KeyPress::upKey)
        direction = -1;
    else if (code == KeyPress::downKey)
        direction = 1;
    else if (code == KeyPress::pageUpKey || code == KeyPress::pageDownKey)
        direction = (code == KeyPress::pageUpKey ? -1 : 1) * jmax(1, list.getHeight() / list.getRowHeight());
    if (direction == 0)
        return false;
    if (!visible.empty())
        list.selectRow(jlimit(0, int(visible.size() - 1), list.getSelectedRow() + direction));
    return true;
}

bool ParameterBrowser::keyPressed(const KeyPress &key)
{
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'f' || key.getKeyCode() == 'F'))
    {
        search.grabKeyboardFocus();
        search.selectAll();
        return true;
    }
    if (key == KeyPress::escapeKey)
    {
        if (search.getText().isNotEmpty())
        {
            search.clear();
            search.grabKeyboardFocus();
        }
        else if (auto *host = findParentComponentOfClass<DocumentWindow>())
            host->closeButtonPressed();
        return true;
    }
    return Component::keyPressed(key);
}

int ParameterBrowser::getNumRows()
{
    return int(visible.size());
}
String ParameterBrowser::getNameForRow(int row)
{
    if (!isPositiveAndBelow(row, int(visible.size())))
        return {};
    size_t i = size_t(visible[size_t(row)]);
    const auto &p = parameters[i];
    auto name = p.groupName.isEmpty() ? nameOf(p) : p.groupName + " / " + nameOf(p);
    return name + ", " + valueOf(p) + (mapped[i] ? ", mapped" : "");
}
void ParameterBrowser::selectedRowsChanged(int)
{
    updateAction();
    repaint(footer);
}
void ParameterBrowser::listBoxItemDoubleClicked(int row, const MouseEvent &)
{
    choose(row);
}
void ParameterBrowser::returnKeyPressed(int row)
{
    choose(row);
}

void ParameterBrowser::paintListBoxItem(int row, Graphics &g, int w, int h, bool selected)
{
    if (!isPositiveAndBelow(row, int(visible.size())))
        return;
    size_t i = size_t(visible[size_t(row)]);
    const auto &p = parameters[i];
    if (selected)
    {
        g.setColour(Colour(0xff302e42));
        g.fillRect(0, 0, w, h);
        g.setColour(accent);
        g.fillRoundedRectangle(0.f, 5.f, 3.f, float(h - 10), 1.4f);
    }
    auto r = Rectangle<int>(11, 0, w - 23, h);
    auto value = r.removeFromRight(jlimit(84, 140, w / 4));
    if (mapped[i])
    {
        auto marker = r.removeFromRight(63);
        ui::icon(g, ui::Icon::autoLine, Rectangle<float>(13, 13).withCentre({float(marker.getX() + 7), h * .5f}),
                 accent);
        drawText(g, "Mapped", marker.withTrimmedLeft(17), brand::font(11.4f), accent);
    }
    drawText(g, valueOf(p), value, brand::mono(12.f), selected ? textColour : secondary,
             Justification::centredRight);
    if (p.groupName.isNotEmpty())
    {
        drawText(g, nameOf(p), r.withTrimmedTop(3).withHeight(22), brand::font(14.7f, true), textColour);
        drawText(g, p.groupName, r.withTrimmedTop(23).withTrimmedBottom(2), brand::font(11.5f), dim);
    }
    else
        drawText(g, nameOf(p), r, brand::font(14.7f, true), textColour);
    g.setColour(line.withAlpha(.56f));
    g.drawHorizontalLine(h - 1, 10.f, float(w - 10));
}

void ParameterBrowser::paint(Graphics &g)
{
    g.fillAll(background);
    g.setColour(surface);
    g.fillRect(titleArea);
    auto mark = Rectangle<float>(30, 30).withCentre({30.f, float(titleArea.getCentreY())});
    g.setColour(accent.withAlpha(.11f));
    g.fillRoundedRectangle(mark, 7);
    ui::icon(g, ui::Icon::autoLine, mark.reduced(6), accent);
    auto title = titleArea.reduced(15, 0).withTrimmedLeft(40);
    drawText(g, device, title.withTrimmedTop(7).withHeight(27), brand::font(22, true), textColour);
    drawText(g,
             String(int(parameters.size())) +
                 (parameters.size() == 1 ? " automatable parameter" : " automatable parameters"),
             title.withTrimmedTop(33).withHeight(18), brand::font(12.3f), secondary);
    g.setColour(line);
    g.drawHorizontalLine(titleArea.getBottom() - 1, 0, float(getWidth()));
    drawText(g, "Parameter", heading.withTrimmedLeft(10), brand::font(12.4f, true), secondary);
    drawText(g, "Current value", heading.withTrimmedRight(12), brand::font(12.4f, true), secondary,
             Justification::centredRight);
    g.setColour(line);
    g.drawHorizontalLine(heading.getBottom() - 1, float(heading.getX()), float(heading.getRight()));
    g.setColour(surface);
    g.fillRect(footer);
    g.setColour(line);
    g.drawHorizontalLine(footer.getY(), 0, float(getWidth()));
    const auto row = list.getSelectedRow();
    if (isPositiveAndBelow(row, int(visible.size())))
        drawText(g, nameOf(parameters[size_t(visible[size_t(row)])]),
                 footer.reduced(15, 0).withRight(action.getX() - 12), brand::font(13.6f, true), secondary);
}

void ParameterBrowser::paintOverChildren(Graphics &g)
{
    if (!visible.empty())
        return;
    String empty = parameters.empty()               ? "No automatable parameters"
                   : onlyMapped && mappedCount == 0 ? "No mapped parameters"
                                                    : "No matching parameters";
    drawText(g, empty, list.getBounds().reduced(12), brand::font(15, true), secondary, Justification::centred);
}

void ParameterBrowser::resized()
{
    auto body = getLocalBounds();
    titleArea = body.removeFromTop(58);
    footer = body.removeFromBottom(49);
    auto inside = body.reduced(13, 0);
    inside.removeFromTop(11);
    auto searchRow = inside.removeFromTop(33);
    if (clear.isVisible())
    {
        clear.setBounds(searchRow.removeFromRight(31));
        searchRow.removeFromRight(4);
    }
    search.setBounds(searchRow);
    inside.removeFromTop(7);
    auto filters = inside.removeFromTop(27);
    all.setBounds(filters.removeFromLeft(106));
    filters.removeFromLeft(5);
    mappedOnly.setBounds(filters.removeFromLeft(103));
    if (groups.isVisible())
    {
        filters.removeFromLeft(10);
        groups.setBounds(filters.removeFromRight(jmin(186, filters.getWidth())));
    }
    inside.removeFromTop(6);
    heading = inside.removeFromTop(23);
    list.setBounds(inside);
    action.setBounds(footer.withTrimmedLeft(getWidth() - 127).reduced(9, 9));
}
} // namespace studio
