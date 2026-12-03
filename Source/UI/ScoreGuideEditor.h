#pragma once
#include "../AI/ScoreGuide.h"
#include "../AI/RhythmGuide.h"
#include "Theme.h"

namespace studio
{
enum class GuideKind { score, rhythm, harmony };
inline const char* guideTitle(GuideKind kind)
{
    return kind == GuideKind::harmony ? "Harmony guide" : kind == GuideKind::rhythm ? "Rhythm guide" : "MIDI score guide";
}
class ScoreGuideEditor final : public juce::Component
{
  public:
    ScoreGuideEditor(const juce::String &candidate, const juce::String &context, bool hasAttachment,
                     std::function<void(juce::String)> apply, std::function<void()> dismiss,
                     GuideKind kind = GuideKind::score)
        : source(context), title(guideTitle(kind)),
          maxCharacters(kind == GuideKind::harmony ? lyria::maxHarmonyCharacters :
                          kind == GuideKind::rhythm ? lyria::maxRhythmCharacters : lyria::maxScoreCharacters),
          onApply(std::move(apply)), onDismiss(std::move(dismiss))
    {
        setTitle(title + " editor");
        setOpaque(true);
        for (juce::Component *c : std::initializer_list<juce::Component *>{&text, &attach, &cancel, &remove})
            addAndMakeVisible(c);
        text.setTitle("Editable " + title);
        text.setTooltip("Edit the musical instructions that will accompany the brief.");
        text.setMultiLine(true, true);
        text.setReturnKeyStartsNewLine(true);
        text.setScrollbarsShown(true);
        text.setInputRestrictions(maxCharacters);
        text.setFont(brand::mono(13));
        text.setColour(juce::TextEditor::backgroundColourId, ui::bg);
        text.setColour(juce::TextEditor::outlineColourId, ui::line);
        text.setText(candidate.substring(0, maxCharacters), false);
        text.setCaretPosition(0);
        text.setTextToShowWhenEmpty(kind == GuideKind::rhythm ? "Describe the pattern, accents and feel to include."
                                                             : "Describe the phrasing, pitches, rhythm or chords to include.", ui::quiet);
        text.onTextChange = [this] { update(); };
        text.onEscapeKey = [this] {
            if (onDismiss)
                onDismiss();
        };
        attach.setTitle("Attach " + title + " to brief");
        attach.primary = true;
        attach.onClick = [this] {
            if (onApply)
                onApply(text.getText().trim());
        };
        cancel.setTitle("Discard " + title + " edits");
        cancel.onClick = onDismiss;
        remove.setTitle("Remove attached " + title);
        remove.setVisible(hasAttachment);
        remove.onClick = [this] {
            if (onApply)
                onApply({});
        };
        setSize(650, 440);
        update();
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced(16, 10);
        r.removeFromTop(60);
        auto row = r.removeFromBottom(32);
        attach.setBounds(row.removeFromRight(115));
        row.removeFromRight(6);
        cancel.setBounds(row.removeFromRight(70));
        remove.setBounds(row.removeFromLeft(104));
        r.removeFromBottom(27);
        text.setBounds(r);
    }
    void paint(juce::Graphics &g) override
    {
        g.fillAll(ui::panel);
        auto r = getLocalBounds().reduced(17, 9);
        ui::label(g, title, r.removeFromTop(29), 21, ui::text, true);
        ui::label(g, source + "   /   Review before attaching to the brief.", r.removeFromTop(23), 13, ui::dim);
        ui::label(g, juce::String(text.getText().length()) + " / " + juce::String(maxCharacters),
                  text.getBounds().translated(0, text.getHeight() + 1).withHeight(21), 11.7f, ui::quiet, false,
                  juce::Justification::centredRight);
    }

  private:
    const juce::String source, title;
    const int maxCharacters;
    std::function<void(juce::String)> onApply;
    std::function<void()> onDismiss;
    juce::TextEditor text;
    ui::Button attach{"Attach guide", ui::Icon::add}, cancel{"Cancel"}, remove{"Remove guide"};
    void update()
    {
        attach.setEnabled(text.getText().trim().isNotEmpty());
        repaint();
    }
};
class ScoreGuideWindow final : public juce::DocumentWindow
{
  public:
    ScoreGuideWindow(juce::Component &owner, const juce::String &candidate, const juce::String &context,
                     bool hasAttachment, std::function<void(juce::String)> apply, GuideKind kind = GuideKind::score)
        : DocumentWindow(guideTitle(kind), ui::bg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setResizable(true, false);
        setResizeLimits(460, 320, 1150, 900);
        setContentOwned(new ScoreGuideEditor(
                            candidate, context, hasAttachment,
                            [this, apply = std::move(apply)](juce::String value) {
                                setVisible(false);
                                if (apply)
                                    apply(std::move(value));
                            },
                            [this] { setVisible(false); }, kind),
                        true);
        centreAroundComponent(&owner, 650, 440);
        setVisible(true);
        toFront(true);
    }
    void closeButtonPressed() override
    {
        setVisible(false);
    }
};
} // namespace studio
