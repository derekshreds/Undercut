#pragma once

#include "../AI/Lyria.h"
#include "Theme.h"
#include <atomic>

namespace studio
{
class LyriaImageEditor final : public juce::Component, private juce::ListBoxModel
{
  public:
    using Apply = std::function<void(std::vector<lyria::ImageReference>)>;

    LyriaImageEditor(juce::File project, std::vector<lyria::ImageReference> current, Apply accept)
        : folder(std::move(project)), images(std::move(current)), apply(std::move(accept))
    {
        using namespace juce;
        for (Component* c : std::initializer_list<Component*>{&list, &add, &remove, &attach, &status})
            addAndMakeVisible(c);
        setOpaque(true);
        list.setModel(this);
        list.setTitle("Images in this generation brief");
        list.setRowHeight(43);
        list.setColour(ListBox::backgroundColourId, Colour(0xff161820));
        list.setColour(ListBox::outlineColourId, ui::line);
        list.setOutlineThickness(1);
        add.onClick = [this] { chooseImages(); };
        remove.onClick = [this] {
            const auto row = list.getSelectedRow();
            if (!isPositiveAndBelow(row, getNumRows())) return;
            images.erase(images.begin() + row);
            refresh(std::min(row, getNumRows() - 1));
        };
        attach.primary = true;
        attach.onClick = [this] {
            if (auto structure = lyria::validateImageReferences(images); structure.failed())
            {
                note(structure.getErrorMessage());
                return;
            }
            for (int i = 0; i < getNumRows(); ++i)
            {
                MemoryBlock bytes;
                if (auto read = lyria::readImageReference(folder, images[size_t(i)], bytes); read.failed())
                {
                    refresh(i);
                    note(read.getErrorMessage());
                    return;
                }
            }
            if (apply) apply(images);
        };
        status.setFont(brand::font(13));
        status.setColour(Label::textColourId, ui::dim);
        refresh(images.empty() ? -1 : 0);
        setSize(666, 420);
    }

    ~LyriaImageEditor() override
    {
        if (cancel) cancel->store(true);
        list.setModel(nullptr);
    }

    void paint(juce::Graphics& g) override
    {
        using namespace juce;
        g.fillAll(ui::bg);
        ui::label(g, "Image references", {18, 10, getWidth() - 36, 27}, 21.f, ui::text, true);
        ui::label(g, "Google receives the copies shown here when you generate.",
                  {18, 39, getWidth() - 36, 20}, 13.f, ui::dim);
        g.setColour(Colour(0xff10151d));
        g.fillRoundedRectangle(view.toFloat(), 6.f);
        if (preview.isValid())
            g.drawImageWithin(preview, view.getX() + 8, view.getY() + 8, view.getWidth() - 16, view.getHeight() - 16,
                              RectanglePlacement::centred | RectanglePlacement::onlyReduceInSize);
        else
            ui::label(g, images.empty() ? "Add a JPEG or PNG to begin." : "Select an available image to preview it.",
                      view.reduced(12), 13.5f, ui::dim, false, Justification::centred);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(18, 12);
        r.removeFromTop(54);
        auto foot = r.removeFromBottom(32);
        attach.setBounds(foot.removeFromRight(129));
        add.setBounds(foot.removeFromLeft(107));
        foot.removeFromLeft(6);
        remove.setBounds(foot.removeFromLeft(88));
        foot.removeFromLeft(7);
        status.setBounds(foot.withTrimmedRight(8));
        r.removeFromBottom(10);
        list.setBounds(r.removeFromLeft(juce::jmin(224, r.getWidth() / 3)));
        r.removeFromLeft(12);
        view = r;
    }

  private:
    int getNumRows() override { return int(images.size()); }
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        if (selected) g.fillAll(juce::Colour(0xff273442));
        const auto& image = images[size_t(row)];
        ui::label(g, image.name.isEmpty() ? "Unavailable image" : image.name, {9, 4, width - 18, 18}, 13.5f, ui::text, true);
        if (lyria::validImageReference(image))
            ui::label(g, juce::String(image.width) + " x " + juce::String(image.height) + " JPEG",
                      {9, 21, width - 18, height - 22}, 12.f, ui::dim);
    }
    void selectedRowsChanged(int row) override
    {
        using namespace juce;
        preview = {};
        if (isPositiveAndBelow(row, getNumRows()))
        {
            const auto& image = images[size_t(row)];
            MemoryBlock bytes;
            if (auto read = lyria::readImageReference(folder, image, bytes); read.failed())
            {
                note(read.getErrorMessage());
                repaint();
                return;
            }
            preview = ImageFileFormat::loadFrom(bytes.getData(), bytes.getSize());
        }
        note(String(getNumRows()) + " of " + String(lyria::maxImageReferences) + " images");
        repaint();
    }
    void note(const juce::String& text)
    {
        status.setText(text, juce::dontSendNotification);
        status.setTooltip(text);
        updateActions();
    }
    void updateActions()
    {
        add.setEnabled(!importing && getNumRows() < lyria::maxImageReferences);
        remove.setEnabled(!importing && juce::isPositiveAndBelow(list.getSelectedRow(), getNumRows()));
        attach.setEnabled(!importing);
    }
    void refresh(int row)
    {
        list.updateContent();
        if (row >= 0) list.selectRow(row);
        else list.deselectAllRows();
        selectedRowsChanged(row);
    }
    void chooseImages()
    {
        using namespace juce;
        chooser = std::make_unique<FileChooser>("Choose image references", File{}, "*.jpg;*.jpeg;*.png");
        chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles |
                             FileBrowserComponent::canSelectMultipleItems,
            [safe = SafePointer<LyriaImageEditor>(this)](const FileChooser& selected) {
                if (safe && !selected.getResults().isEmpty()) safe->importImages(selected.getResults());
            });
    }
    void importImages(const juce::Array<juce::File>& files)
    {
        using namespace juce;
        if (importing) return;
        if (files.size() > lyria::maxImageReferences - getNumRows())
        {
            note("This brief can contain up to 10 images.");
            return;
        }
        importing = true;
        note("Preparing image copies...");
        auto stop = std::make_shared<std::atomic<bool>>(false);
        cancel = stop;
        const bool launched = Thread::launch([safe = SafePointer<LyriaImageEditor>(this), project = folder,
                                              files, stop, prior = images]() mutable {
            String firstProblem;
            const int previousCount = int(prior.size());
            try
            {
                for (const auto& file : files)
                {
                    if (stop->load()) return;
                    lyria::ImageReference image;
                    if (auto result = lyria::collectImageReference(project, file, image); result.failed())
                    {
                        if (firstProblem.isEmpty()) firstProblem = result.getErrorMessage();
                        continue;
                    }
                    if (std::none_of(prior.begin(), prior.end(), [&](const auto& item) { return item.sha256 == image.sha256; }))
                        prior.push_back(std::move(image));
                }
            }
            catch (const std::exception&)
            {
                firstProblem = "Could not prepare the selected images.";
            }
            MessageManager::callAsync([safe, stop, result = std::move(prior), firstProblem, previousCount]() mutable {
                if (!safe || stop->load()) return;
                safe->importing = false;
                safe->images = std::move(result);
                const bool added = safe->getNumRows() > previousCount;
                safe->refresh(added ? previousCount : safe->list.getSelectedRow());
                if (firstProblem.isNotEmpty()) safe->note(firstProblem);
                else if (!added) safe->note("These images are already in the brief.");
            });
        });
        if (!launched)
        {
            importing = false;
            note("Could not start image preparation.");
        }
    }

    juce::File folder;
    std::vector<lyria::ImageReference> images;
    Apply apply;
    juce::ListBox list;
    juce::Image preview;
    juce::Rectangle<int> view;
    std::unique_ptr<juce::FileChooser> chooser;
    std::shared_ptr<std::atomic<bool>> cancel;
    ui::Button add{"Add images", ui::Icon::add}, remove{"Remove"}, attach{"Use images"};
    juce::Label status;
    bool importing = false;
};

class LyriaImageWindow final : public juce::DocumentWindow
{
  public:
    LyriaImageWindow(juce::Component& owner, const juce::File& folder, std::vector<lyria::ImageReference> images,
                     LyriaImageEditor::Apply apply)
        : DocumentWindow("Lyria image references", ui::bg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new LyriaImageEditor(folder, std::move(images), std::move(apply)), true);
        setResizable(true, false);
        setResizeLimits(585, 350, 1050, 740);
        centreAroundComponent(&owner, 666, 420);
        setVisible(true);
    }
    void closeButtonPressed() override { setVisible(false); clearContentComponent(); }
};
} // namespace studio
