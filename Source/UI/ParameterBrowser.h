#pragma once

#include "../Engine/Engine.h"
#include "Theme.h"
#include <functional>

namespace studio
{
class ParameterBrowser final : public juce::Component, private juce::ListBoxModel
{
  public:
    using Format = std::function<juce::String(const juce::String &, float)>;
    using IsBound = std::function<bool(const juce::String &)>;
    using Pick = std::function<void(ParameterInfo)>;

    ParameterBrowser(juce::String deviceName, std::vector<ParameterInfo> params, Format, IsBound, Pick);
    ~ParameterBrowser() override;
    void refreshBindings();
    void paint(juce::Graphics &) override;
    void paintOverChildren(juce::Graphics &) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress &) override;
    void parentHierarchyChanged() override;

  private:
    class SearchField final : public juce::TextEditor
    {
      public:
        std::function<bool(const juce::KeyPress &)> navigate;
        bool keyPressed(const juce::KeyPress &key) override
        {
            return (navigate && navigate(key)) || juce::TextEditor::keyPressed(key);
        }
    };
    void refilter();
    void updateAction();
    void choose(int row);
    void setMappedOnly(bool);
    bool navigateSearch(const juce::KeyPress &);
    juce::String valueOf(const ParameterInfo &) const;
    int getNumRows() override;
    juce::String getNameForRow(int) override;
    void paintListBoxItem(int, juce::Graphics &, int, int, bool) override;
    void selectedRowsChanged(int) override;
    void listBoxItemDoubleClicked(int, const juce::MouseEvent &) override;
    void returnKeyPressed(int) override;

    juce::String device;
    std::vector<ParameterInfo> parameters;
    Format format;
    IsBound bound;
    Pick onPick;
    std::vector<juce::String> keywords;
    std::vector<bool> mapped;
    std::vector<int> visible;
    juce::StringArray groupNames;
    SearchField search;
    juce::TextButton clear;
    ui::Button all{"All parameters"}, mappedOnly{"Mapped"};
    juce::ComboBox groups;
    juce::ListBox list;
    ui::Button action{"Add lane", ui::Icon::autoLine};
    juce::Rectangle<int> titleArea, heading, footer;
    int mappedCount = 0;
    bool onlyMapped = false, firstFocus = true;
};
} // namespace studio
