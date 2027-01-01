#include "NodeView.h"
#include "Canvas.h"

using juce::Rectangle;
using juce::String;
using theme::utf;

static constexpr int headerHeight = 26;

template <typename C, typename... Args>
C& NodeView::make (Args&&... args)
{
    auto* c = new C (std::forward<Args> (args)...);
    owned.add (c);
    addAndMakeVisible (c);
    return *c;
}

NodeView::NodeView (App& a, Canvas& c, NodeID nodeId, NodeID boardId) : id (nodeId), board (boardId), app (a), canvas (c)
{
    setWantsKeyboardFocus (false);

    close.setButtonText (utf ("×"));
    close.setTitle ("Remove block");
    close.setTooltip ("Remove");
    close.getProperties().set ("plain", true);
    close.onClick = [this] { canvas.removeNode (id); };
    addAndMakeVisible (close);

    power.setTitle ("Bypass");
    power.getProperties().set ("plain", true);
    power.onClick = [this] { togglePower(); };
    addAndMakeVisible (power);

    const auto button = [this] (juce::TextButton& b, const char* text, const char* tip, std::function<void()> action)
    {
        b.setButtonText (utf (text));
        b.setTitle (tip);
        b.setTooltip (tip);
        b.getProperties().set ("plain", true);
        b.onClick = std::move (action);
        addAndMakeVisible (b);
    };
    if (proc()->kind == "board")
        button (direction, "→", "Direction", [this] { canvas.toggleVertical (id); });
    if (isPedal())
    {
        button (change, "…", "Change effect", [this] { canvas.showPedalMenu (board, 0, id, &change); });
        button (moveLeft, "←", "Move left", [this] { canvas.movePedal (id, -1); });
        button (moveRight, "→", "Move right", [this] { canvas.movePedal (id, 1); });
    }
    if (proc()->midiOut)
        addAndMakeVisible (*(monitor = std::make_unique<MidiMonitor>()));
    else
        addAndMakeVisible (meter);

    build();
    refresh();
}

void NodeView::togglePower()
{
    if (auto* p = proc())
    {
        app.engine.beginEdit();
        p->bypassed = ! p->bypassed;
        app.engine.syncBoards();
        canvas.refreshNodes();
        canvas.edited();
    }
}

ParamSlider& NodeView::slider (const char* name, bool withLabel)
{
    auto& s = make<ParamSlider> (*proc()->param (name), withLabel);
    s.beforeEdit = [this] { app.engine.beginEdit(); };
    s.afterEdit = [this] { canvas.edited(); };
    sliders.push_back (&s);
    return s;
}

juce::ToggleButton& NodeView::toggle (const char* name, const String& label)
{
    auto& b = make<juce::ToggleButton> (label);
    b.getProperties().set ("param", name);
    b.onClick = [this, &b, n = String (name)]
    {
        if (auto* p = proc())
        {
            app.engine.beginEdit();
            p->param (n)->value = b.getToggleState() ? 1.0f : 0.0f;
            canvas.edited();
        }
    };
    toggles.add (&b);
    return b;
}

juce::ComboBox& NodeView::choice (const char* name)
{
    auto& box = make<juce::ComboBox>();
    box.setTitle (proc()->param (name)->name);
    box.addItemList (proc()->param (name)->choices, 1);
    box.getProperties().set ("param", name);
    box.onChange = [this, &box, n = String (name)]
    {
        if (auto* p = proc())
        {
            app.engine.beginEdit();
            p->param (n)->value = (float) box.getSelectedItemIndex();
            refresh();
            canvas.edited();
        }
    };
    return box;
}

/** Declares the rows of controls for this kind of block. */
void NodeView::build()
{
    auto* p = proc();
    const auto one = [] (juce::Component& c) { return Row { { { &c, 0 } }, {}, 0 }; };

    const auto fileRow = [&] (bool impulse)
    {
        auto& previous = make<juce::TextButton> (utf ("←"));
        auto& name = make<juce::TextButton> ("choose");
        auto& next = make<juce::TextButton> (utf ("→"));
        previous.setTooltip ("Previous file in this folder");
        next.setTooltip ("Next file in this folder");
        name.setTooltip ("Choose from the library");
        previous.onClick = [this] { step (-1); };
        next.onClick = [this] { step (1); };
        name.onClick = [this, impulse] { showFileMenu (impulse); };
        fileButton = &name;
        rows.push_back ({ { { &previous, 24 }, { &name, 0 }, { &next, 24 } }, {}, 6 });
    };

    if (p->kind == "input" || p->kind == "output")
    {
        const bool isInput = p->kind == "input";
        if (! isInput)
        {
            device = &make<juce::ComboBox>();
            device->setTitle ("Output device");
            device->onChange = [this]
            {
                if (auto* out = dynamic_cast<OutputProcessor*> (proc()))
                {
                    app.engine.beginEdit();
                    const auto index = device->getSelectedItemIndex();
                    out->device = index <= 0 ? String() : device->getItemText (index);
                    app.host.syncOutputs();
                    app.engine.routingChanged();
                    refresh();
                    canvas.edited();
                }
            };
            rows.push_back ({ { { device, 0 } }, "device", 4 });
        }

        left = &make<juce::ComboBox>();
        right = &make<juce::ComboBox>();
        left->setTitle (isInput ? "Left source" : "Left goes to");
        right->setTitle (isInput ? "Right source" : "Right goes to");
        for (auto* box : { left, right })
            box->onChange = [this, box]
            {
                if (auto* in = dynamic_cast<InputProcessor*> (proc()))
                    channelChosen (*box, box == left ? in->left : in->right);
                else if (auto* out = dynamic_cast<OutputProcessor*> (proc()))
                    channelChosen (*box, box == left ? out->left : out->right);
            };
        rows.push_back ({ { { left, 0 } }, isInput ? utf ("L ←") : utf ("L →"), 4 });
        rows.push_back ({ { { right, 0 } }, isInput ? utf ("R ←") : utf ("R →"), 6 });
        rows.push_back (one (slider ("level")));
        if (! isInput)
            rows.push_back (one (toggle ("mono", "Mono sum")));
    }
    else if (p->kind == "nam")
    {
        fileRow (false);
        rows.push_back (one (slider ("input")));
        rows.push_back (one (slider ("output")));
        size = &choice ("size");
        size->setTooltip ("Lite uses less CPU. Only for captures that contain several sizes.");
        rows.push_back ({ { { &toggle ("normalise", "Normalize"), 104 }, { &toggle ("stereo", "Stereo"), 78 }, { size, 0 } }, {}, 0 });
        toggles[0]->setTooltip ("Plays every capture equally loud");
        toggles[1]->setTooltip ("Processes left and right separately (twice the CPU)");
    }
    else if (p->kind == "cab")
    {
        fileRow (true);
        for (auto* n : { "low", "high", "level" })
            rows.push_back (one (slider (n)));
    }
    else if (p->kind == "midiin")
    {
        device = &make<juce::ComboBox>();
        device->setTitle ("MIDI device");
        device->setTooltip ("Which keyboard, pads or pedals are heard here. Add another MIDI input for another device");
        device->onChange = [this]
        {
            if (auto* in = dynamic_cast<MidiInputProcessor*> (proc()); in != nullptr && device->getSelectedId() > 0)
            {
                app.engine.beginEdit();
                in->setDevice (device->getSelectedId() == 1 ? String() : device->getItemText (device->getSelectedItemIndex()));
                refresh();
                canvas.edited();
            }
        };
        midiChannel = &choice ("channel");
        midiChannel->setTooltip ("Only what is sent on this MIDI channel, or on all of them");
        rows.push_back ({ { { device, 0 } }, "device", 4 });
        rows.push_back ({ { { midiChannel, 0 } }, "channel", 4 });
    }
    else if (p->kind == "midifilter")
    {
        for (size_t i = 0; i < MidiFilterProcessor::groups.size(); i += 2)
        {
            Row row;
            for (auto& group : { MidiFilterProcessor::groups[i], MidiFilterProcessor::groups[i + 1] })
            {
                auto& b = toggle (group.id, group.name);
                b.setTooltip (group.tip);
                row.items.push_back ({ &b, 0 });
            }
            rows.push_back (std::move (row));
        }
    }
    else if (p->kind == "plugin" || p->kind == "instrument")
    {
        openButton = &make<juce::TextButton> ("Open editor");
        openButton->onClick = [this]
        {
            auto* plugin = dynamic_cast<PluginProcessor*> (proc());
            if (plugin == nullptr)
                return;
            if (plugin->getInstance() != nullptr)
                app.openEditor (id);
            else
                juce::MessageManager::callAsync ([&a = app, n = id]     // replaces this view
                {
                    if (! a.engine.reload (n))
                        if (auto* q = a.engine.get (n))
                            a.say (q->displayName() + ": " + q->errorText());
                });
        };
        rows.push_back (one (*openButton));
    }
    else if (p->kind == "split")
    {
        rows.push_back ({ { { &choice ("mode"), 0 } }, {}, 6 });
        size = dynamic_cast<juce::ComboBox*> (owned.getLast());
        for (auto* n : { "a", "b", "freq" })
            rows.push_back (one (slider (n)));
    }
    else if (dynamic_cast<SwitchProcessor*> (p) != nullptr)
    {
        for (int i = 0; i < SwitchProcessor::positions; ++i)
        {
            auto& b = make<juce::TextButton>();
            b.onClick = [this, i] { canvas.setSwitch (id, i); };
            positions.add (&b);
            rows.push_back ({ { { &b, 0 } }, {}, 4 });
        }
    }
    else if (p->kind == "volume")
    {
        rows.push_back (one (slider ("level")));
        mute = &make<juce::TextButton>();
        mute->setTitle ("Mute");
        mute->onClick = [this]
        {
            if (auto* q = proc())
            {
                app.engine.beginEdit();
                q->param ("mute")->value = q->param ("mute")->on() ? 0.0f : 1.0f;
                canvas.edited();
                refresh();
            }
        };
        rows.push_back ({ { { mute, 0 } }, {}, 6, 30 });
    }
    else if (p->kind.startsWith ("mix"))
    {
        for (int i = 1; i <= p->numInPorts; ++i)
        {
            const String n (i);
            rows.push_back (one (slider (("level" + n).toRawUTF8())));
            rows.push_back ({ { { &slider (("pan" + n).toRawUTF8()), 0 } }, {}, 0 });
            rows.push_back ({ { { &toggle (("invert" + n).toRawUTF8(), "Invert phase"), 0 } }, {}, 6 });
        }
        rows.push_back (one (slider ("master")));
    }
    else if (dynamic_cast<RecorderProcessor*> (p) != nullptr)
    {
        const auto button = [this] (const char* text, const char* name, std::function<void (RecorderProcessor&)> action)
        {
            auto& b = make<juce::TextButton> (text);
            b.setTitle (name);
            b.onClick = [this, action = std::move (action)]
            {
                if (auto* r = dynamic_cast<RecorderProcessor*> (proc()))
                    action (*r);
                refreshRecorder();
            };
            return &b;
        };
        record = button ("record", "Record", [this] (RecorderProcessor& r)
        {
            r.isRecording() ? r.stop (describeRig (app.engine, id)) : (void) r.start (describeRig (app.engine, id));
        });
        record->getProperties().set ("big", true);
        saveTake = button ("save mp3", "Save as MP3", [this] (RecorderProcessor& r)
        {
            app.engine.player.stop (r.lastFile());
            r.save();
        });
        saveTake->setTooltip ("Saves the last take, named after the time it began. Its description lists the blocks and their settings.");
        discard = button ("delete", "Delete take", [this] (RecorderProcessor& r)
        {
            app.engine.player.stop (r.lastFile());
            r.discard();
        });
        recordings = button ("", "Folder for recordings", [this] (RecorderProcessor&) { chooseRecordings(); });
        auto* show = button ("show", "Show recordings", [] (RecorderProcessor& r)
        {
            r.folder.createDirectory();
            (r.lastFile().existsAsFile() ? r.lastFile() : r.folder).revealToUser();
        });
        rows.push_back ({ { { record, 0 } }, {}, 4 });
        rows.push_back ({ { { saveTake, 0 }, { discard, 76 } }, {}, 4 });
        rows.push_back (one (toggle ("trim", "Trim silence at both ends")));
        rows.push_back (one (slider ("threshold")));
        rows.push_back ({ { { recordings, 0 }, { show, 60 } }, "to", 8 });
        for (int i = 0; i < recordings::shown; ++i)
        {
            Recording r { &make<juce::TextButton>(), &make<juce::TextButton>(), {} };
            r.name->getProperties().set ("left", true);
            r.name->getProperties().set ("plain", true);
            r.name->onClick = [this, i] { playOrStop (list[(size_t) i].file); };
            r.name->setTitle ("Play recording");
            r.convert->onClick = [this, i] { convert (list[(size_t) i].file); };
            list.push_back (r);
            rows.push_back ({ { { r.name, 0 }, { r.convert, 60 } }, {}, i + 1 == recordings::shown ? 4 : 0 });
        }
    }
    else if (LooperProcessor::isKind (p->kind))
        buildLooper();
    else if (p->kind == "spectrum")
    {
        spectrum = &make<SpectrumDisplay>();
        rows.push_back ({ { { spectrum, 0 } }, {}, 6, 286 });
        auto &view = choice ("view"), &detail = choice ("detail");
        view.setTooltip ("Spectrum: now. Spectrogram: the last seconds, the newest at the top");
        detail.setTooltip ("Fast follows quick notes, fine pitch tells low notes apart");
        rows.push_back ({ { { &view, 110 }, { &detail, 110 }, { &toggle ("freeze", "Freeze"), 0 } }, {}, 0 });
        auto& colours = choice ("colours");
        colours.setTooltip ("The colours of the spectrogram, from soft to loud");
        auto& lowest = slider ("floor");
        lowest.setTooltip ("The softest sound that is shown");
        auto& hills = toggle ("ridges", "Ridges");
        hills.setTooltip ("Draws the spectrogram as lines, one behind the other, like the cover of Joy Division's \"Unknown Pleasures\"");
        rows.push_back ({ { { &colours, 126 }, { &hills, 84 }, { &lowest, 0 } }, {}, 0 });
    }
    else if (p->kind == "board")
    {
        layoutPedals ({});
        return;
    }
    else
    {
        for (auto& q : p->params)
            rows.push_back (one (slider (q->id.toRawUTF8())));
    }

    fitHeight();
}

void NodeView::fitHeight()
{
    if (isNode())
    {
        for (auto* c : getChildren())
            c->setVisible (false);
        setSize (nodeSize + overhang * 2, nodeSize);
        return;
    }
    int height = headerHeight + 18 + 8;         // info line
    for (auto& r : rows)
        height += r.hidden ? 0 : r.height + 2 + r.gap;
    height += rowHeight + 6;                    // meter
    height += height % 2;                       // the middle is a whole pixel
    const bool grows = height > expandedHeight && expandedHeight > 0;
    expandedHeight = height;
    if (collapsed)
        return;
    if (getHeight() == height)
        resized();              // the rows may have other heights, even if all together are the same
    else
        setSize (cardWidthOf (proc()->kind) + overhang * 2, height);
    if (grows)
        canvas.hasGrown (id);
    else
        canvas.repaint();       // its cables
}

//==============================================================================
int NodeView::cardWidthFor (const Engine& e, NodeID id)
{
    if (e.isCollapsed (id))
        return collapsedWidth;

    const auto pedals = e.getPedals (id);
    if (pedals.empty())
        return e.get (id) != nullptr ? cardWidthOf (e.get (id)->kind) : cardWidth;
    int sum = plusSize, widest = 0;
    for (auto pedal : pedals)
    {
        const auto w = cardWidthFor (e, pedal);
        sum += w + plusSize;
        widest = juce::jmax (widest, w);
    }
    return boardMargin * 2 + (e.isVertical (id) ? widest + footGap + footWidth : sum);
}

/** A small switch still has its buttons: squares beside the ports. A small volume can be muted. */
void NodeView::showControls()
{
    for (auto* b : positions)
        b->setVisible (true);
    if (mute != nullptr)
        mute->setVisible (true);
}

void NodeView::setCollapsed (bool shouldBe)
{
    if (collapsed == shouldBe)
        return;
    collapsed = shouldBe;
    for (auto* c : getChildren())
        c->setVisible (! collapsed);
    showControls();

    const auto* p = proc();
    if (collapsed && p != nullptr)
        setSize (collapsedWidth + overhang * 2,
                 headerHeight + (positions.isEmpty() ? portPitch : squarePitch) * (isPedal() ? 0 : juce::jmax (0, juce::jmax (p->numInPorts, p->numOutPorts) - 1)));
    else if (expandedHeight > 0)        // a board is laid out by layoutPedals
        setSize (cardWidthOf (p != nullptr ? p->kind : String()) + overhang * 2, expandedHeight);
    resized();
    repaint();
}

//==============================================================================
void NodeView::layoutPedals (const std::vector<NodeView*>& list)
{
    pedals = list;
    if (collapsed)
    {
        for (auto* v : pedals)
            v->setVisible (false);
        return;
    }
    const auto count = (int) pedals.size();
    const auto top = headerHeight + boardMargin;

    while (plus.size() <= count)
    {
        const auto slot = plus.size();
        auto* b = plus.add (new juce::TextButton());
        b->setTitle ("Add effect");
        b->setTooltip ("Add effect here");
        b->onClick = [this, slot, b] { canvas.showPedalMenu (id, slot, {}, b); };
        addAndMakeVisible (b);
    }
    for (int i = 0; i < plus.size(); ++i)
    {
        plus[i]->setVisible (i <= count);
        plus[i]->setButtonText (count == 0 ? "+ add effect" : "+");
    }

    while (feet.size() < count)
    {
        const auto i = (size_t) feet.size();
        auto* b = feet.add (new juce::TextButton());
        b->setTitle ("Pedal on or off");
        b->getProperties().set ("big", true);
        b->onClick = [this, i]
        {
            if (i < pedals.size())
                pedals[i]->togglePower();
        };
        addAndMakeVisible (b);
    }
    for (int i = 0; i < feet.size(); ++i)
        feet[i]->setVisible (i < count);

    // The board is exactly as large as its contents.
    const auto width = cardWidthFor (app.engine, id);
    auto x = overhang + boardMargin, y = top;
    int height = 0;

    if (count == 0)
    {
        plus[0]->setBounds (x, y, width - boardMargin * 2, 24);
        height = 24;
    }
    else if (vertical)
    {
        const auto column = width - footGap - footWidth;
        for (int i = 0; i <= count; ++i)
        {
            plus[i]->setBounds (overhang + column / 2 - 14, y + 3, 28, plusSize - 6);
            y += plusSize;
            if (i < count)
            {
                auto& v = *pedals[(size_t) i];
                v.setVisible (true);
                v.setTopLeftPosition ((column - v.card().getWidth()) / 2, y);
                feet[i]->setBounds (overhang + width - boardMargin - footWidth, y, footWidth, v.getHeight());
                y += v.getHeight();
            }
        }
        height = y - top;
    }
    else
    {
        for (int i = 0; i <= count; ++i)
        {
            plus[i]->setBounds (x + 2, 0, plusSize - 4, headerHeight - 6);
            x += plusSize;
            if (i < count)
            {
                auto& v = *pedals[(size_t) i];
                v.setVisible (true);
                v.setTopLeftPosition (x - overhang, top);
                height = juce::jmax (height, v.getHeight());
                feet[i]->setBounds (x, 0, v.card().getWidth(), footHeight);
                x += v.card().getWidth();
            }
        }
        const auto tallest = height;
        height += footGap;      // all in one line, below the tallest pedal
        for (int i = 0; i < count; ++i)
            feet[i]->setTopLeftPosition (feet[i]->getX(), top + height);
        height += footHeight;

        // The signal comes in at the middle of the side, so that is where it goes on.
        const auto middle = (top + height + boardMargin) / 2;
        for (int i = 0; i <= count; ++i)
            plus[i]->setCentrePosition (plus[i]->getBounds().getCentreX(), middle);
        for (auto* v : pedals)
            v->setTopLeftPosition (v->getX(), juce::jlimit (top, top + tallest - v->getHeight(), middle - v->getHeight() / 2));
    }
    refreshFeet();
    height += height % 2;
    setSize (width + overhang * 2, top + height + boardMargin);
    resized();
}

void NodeView::refreshFeet()
{
    const auto* p = proc();
    for (size_t i = 0; i < pedals.size() && (int) i < feet.size(); ++i)
        if (const auto* pedal = pedals[i]->proc())
        {
            auto& b = *feet[(int) i];
            b.setToggleState (! pedal->bypassed, juce::dontSendNotification);
            b.setButtonText (pedal->bypassed ? "OFF" : "ON");
            b.setTooltip (pedal->bypassed ? "Bypassed: click to switch on" : "Click to bypass");
            b.setAlpha (p != nullptr && p->bypassed ? 0.45f : 1.0f);      // the whole board is off
        }
}

int NodeView::slotAt (juce::Point<int> at, NodeID except) const
{
    if (collapsed)      // the pedals have no place now
        return (int) pedals.size();
    int slot = 0;
    for (auto* v : pedals)
        if (const auto centre = v->getBounds().getCentre(); v->id != except && (vertical ? centre.y < at.y : centre.x < at.x))
            ++slot;
    return slot;
}

void NodeView::resized()
{
    if (collapsed)
    {
        if (const auto* sw = dynamic_cast<SwitchProcessor*> (proc()))
            for (int i = 0; i < positions.size(); ++i)
                positions[i]->setBounds (Rectangle<int> (square, square)
                    .withCentre ({ sw->choosesInput ? card().getX() + margin + square / 2 : card().getRight() - margin - square / 2, portOffset (sw->choosesInput, i) }));
        if (mute != nullptr)
            mute->setBounds (card().withTrimmedRight (margin).removeFromRight (muteWidth).withSizeKeepingCentre (muteWidth, square));
        return;
    }
    auto header = card().removeFromTop (headerHeight).reduced (3);
    if (! isPedal())
        header.removeFromRight (8);     // keep clear of the output port
    close.setBounds (header.removeFromRight (20));
    power.setBounds (header.removeFromRight (20));
    if (isPedal())
        for (auto* b : { &moveRight, &moveLeft, &change })
            b->setBounds (header.removeFromRight (20));

    if (auto* p = proc(); p != nullptr && p->kind == "board")
    {
        direction.setBounds (header.removeFromRight (20));
        return;     // no meter: every pedal has one
    }

    auto area = card().reduced (margin, 0).withTrimmedTop (headerHeight + 22);
    for (auto& r : rows)
    {
        if (r.hidden)
            continue;
        auto line = area.removeFromTop (r.height);
        area.removeFromTop (2 + r.gap);
        if (r.label.isNotEmpty())
            line.removeFromLeft (r.label == "device" || r.label == "channel" ? 56 : r.label == "click" || r.label == "snap" || r.label == "start" || r.label == "live" ? 42 : 34);

        int fixed = 0, flexible = 0;
        for (auto& [c, w] : r.items)
        {
            fixed += w;
            flexible += w == 0 ? 1 : 0;
        }
        const auto spacing = 6 * ((int) r.items.size() - 1);
        const auto each = flexible > 0 ? (line.getWidth() - fixed - spacing) / flexible : 0;
        for (auto& [c, w] : r.items)
        {
            c->setBounds (line.removeFromLeft (w == 0 ? each : w));
            line.removeFromLeft (6);
        }
    }
    meter.setBounds (area.removeFromTop (rowHeight));
    if (monitor != nullptr)
        monitor->setBounds (meter.getBounds());
}

//==============================================================================
void NodeView::fillChannels (juce::ComboBox& box, const juce::StringArray& names, int current)
{
    box.clear (juce::dontSendNotification);
    box.addItem ("none", 1);
    for (int i = 0; i < names.size(); ++i)
    {
        // "1" or "Input 1" is as useful as it gets; repeat the number only if it's missing.
        const String number (i + 1);
        box.addItem (names[i].contains (number) ? names[i] : number + "  " + names[i], i + 2);
    }
    if (current >= names.size())
        box.addItem (String (current + 1) + " (missing)", current + 2);
    box.setSelectedId (current + 2, juce::dontSendNotification);
}

void NodeView::channelChosen (juce::ComboBox& box, int& target)
{
    if (box.getSelectedId() <= 0)
        return;
    app.engine.beginEdit();
    target = box.getSelectedId() - 2;
    app.engine.routingChanged();
    canvas.edited();
}

void NodeView::refresh()
{
    auto* p = proc();
    if (p == nullptr)
        return;

    for (auto* s : sliders)
        s->refresh();
    for (auto* t : toggles)
        t->setToggleState (p->param (t->getProperties()["param"].toString())->on(), juce::dontSendNotification);

    power.setVisible (p->bypassMode != RigProcessor::Bypass::none);
    power.setButtonText (p->bypassed ? utf ("○") : utf ("●"));
    const bool mutes = p->bypassMode == RigProcessor::Bypass::mute;
    power.setTooltip (mutes ? (p->bypassed ? "Muted: click to play" : "Click to mute")
                            : (p->bypassed ? "Bypassed: click to switch on" : "Click to bypass"));

    for (auto* c : owned)
        c->setAlpha (p->isOff() ? 0.45f : 1.0f);
    if (isPedal())
    {
        const auto index = app.engine.pedalIndex (id);
        vertical = app.engine.isVertical (board);
        moveLeft.setButtonText (vertical ? utf ("↑") : utf ("←"));
        moveRight.setButtonText (vertical ? utf ("↓") : utf ("→"));
        moveLeft.setTooltip (vertical ? "Move up" : "Move left");
        moveRight.setTooltip (vertical ? "Move down" : "Move right");
        moveLeft.setEnabled (index > 0);
        moveRight.setEnabled (index + 1 < (int) app.engine.getPedals (board).size());
    }

    const auto previousInfo = info, previousError = error;
    String tip;
    error = p->errorText();
    if (record == nullptr && midiButton == nullptr && spectrum == nullptr)
        info.clear();

    if (auto* in = dynamic_cast<InputProcessor*> (p))
    {
        fillChannels (*left, app.host.inputChannels(), in->left);
        fillChannels (*right, app.host.inputChannels(), in->right);
        info = app.host.getSetup().inputDeviceName;
        if (info.isEmpty())
            info = "no input device";
    }
    else if (auto* out = dynamic_cast<OutputProcessor*> (p))
    {
        const auto main = app.host.getSetup().outputDeviceName;
        device->clear (juce::dontSendNotification);
        device->addItem ("main", 1);
        int i = 2, chosen = 1;
        for (auto& name : app.host.outputDevices())
        {
            if (name == main)
                continue;
            device->addItem (name, i);
            if (name == out->device)
                chosen = i;
            ++i;
        }
        if (out->device.isNotEmpty() && out->device != main && chosen == 1)
        {
            device->addItem (out->device, i);
            chosen = i;
        }
        device->setSelectedId (chosen, juce::dontSendNotification);

        fillChannels (*left, app.host.outputChannels (out->device), out->left);
        fillChannels (*right, app.host.outputChannels (out->device), out->right);
        info = out->device.isEmpty() || out->device == main ? main : out->device;
        if (info.isEmpty())
            info = "no output device";
        error = app.host.outputError (out->device);
    }
    else if (auto* nam = dynamic_cast<NamProcessor*> (p))
    {
        info = nam->isLoading() ? "loading..." : nam->hasModel() ? nam->infoText() : "no capture loaded";
        size->setVisible (nam->canChangeSize());
        size->setSelectedItemIndex ((int) p->param ("size")->get(), juce::dontSendNotification);
        fileButton->setButtonText (nam->getFile() == juce::File() ? "choose capture"
                                                                  : theme::shorten (nam->displayName(), 25));
    }
    else if (auto* cab = dynamic_cast<CabProcessor*> (p))
    {
        info = cab->file == juce::File() ? "no impulse response loaded" : "impulse response";
        fileButton->setButtonText (cab->file == juce::File() ? "choose file" : theme::shorten (cab->displayName(), 25));
    }
    else if (auto* plugin = dynamic_cast<PluginProcessor*> (p))
    {
        info = plugin->description.manufacturerName + " / "
             + (plugin->description.pluginFormatName == "AudioUnit" ? "AU" : plugin->description.pluginFormatName);
        if (p->midiIn && ! canvas.isPortUsed (id, true, 0))
            info = "connect a MIDI input to play it";
        openButton->setButtonText (plugin->getInstance() != nullptr ? "Open editor" : "Load plugin");
    }
    else if (auto* keys = dynamic_cast<MidiInputProcessor*> (p))
        refreshMidiInput (*keys);
    else if (p->kind == "midifilter")
        info = p->isOff() ? "off: everything passes" : "lets through what is ticked";
    else if (p->kind == "split")
    {
        size->setSelectedItemIndex ((int) p->param ("mode")->get(), juce::dontSendNotification);
        sliders.back()->setVisible (p->param ("mode")->get() > 1.5f);
        info = "one signal, two paths";
    }
    else if (p->kind.startsWith ("mix"))
        info = "joins " + String (p->numInPorts) + " paths";
    else if (auto* sw = dynamic_cast<SwitchProcessor*> (p))
    {
        const auto keys = app.engine.switchKeys (id);
        for (int i = 0; i < positions.size(); ++i)
        {
            const auto key = keys.substring (i, i + 1);
            const auto neighbour = neighbourAt (sw->choosesInput, i);
            positions[i]->setTitle ("Position " + String (i + 1));
            positions[i]->setTooltip ((collapsed ? neighbour : String()) + (key.isEmpty() ? String() : (collapsed ? "\nKey " : "Key ") + key));
            positions[i]->setButtonText (collapsed ? (key.isEmpty() ? String (i + 1) : key) : (key.isEmpty() ? String ("-") : key) + "  " + theme::shorten (neighbour, 27));
            positions[i]->setToggleState (i == sw->position(), juce::dontSendNotification);
        }
        info = keys.isEmpty() ? String ("one at a time: click")
                              : "one at a time: click, or keys " + keys.substring (0, 1) + "-" + keys.getLastCharacters (1);
    }
    else if (p->kind == "board")
    {
        const auto count = app.engine.getPedals (id).size();
        vertical = app.engine.isVertical (id);
        direction.setButtonText (vertical ? utf ("↓") : utf ("→"));
        direction.setTooltip (vertical ? "In a column. Click for a row" : "In a row. Click for a column");
        tip = String (count) + (count == 1 ? " effect" : " effects");
        refreshFeet();
    }
    else if (p->kind == "node")
        tip = "Node: copies its input to every cable that begins here.\nDrag the right side to connect, the middle to move";
    else if (p->kind == "volume")
    {
        const bool muted = p->param ("mute")->on();
        mute->setButtonText (muted ? "muted" : "mute");
        mute->setToggleState (muted && ! p->isOff(), juce::dontSendNotification);
        mute->setEnabled (! p->isOff());
        mute->setTooltip (muted ? "Lets the signal through again" : "Cuts the signal off");
        info = p->isOff() ? "off: the signal passes unchanged" : muted ? "the signal is cut off" : "changes the level";
    }
    else if (p->kind == "gate")
        info = "silences hum between notes";
    else if (record != nullptr)
        refreshRecorder();
    else if (midiButton != nullptr)
        refreshLooper();
    else if (spectrum != nullptr)
        for (auto* c : owned)
            if (auto* box = dynamic_cast<juce::ComboBox*> (c))
                box->setSelectedItemIndex ((int) p->param (box->getProperties()["param"].toString())->get(), juce::dontSendNotification);

    if (collapsed)      // some of the lines above show controls
        for (auto* c : getChildren())
            c->setVisible (false);
    showControls();
    setTooltip (error.isNotEmpty() ? error : tip);
    if (info != previousInfo || error != previousError)
        repaint();
    else
        repaint (collapsed ? getLocalBounds() : card().removeFromTop (headerHeight));
}

void NodeView::refreshMidiInput (MidiInputProcessor& in)
{
    auto connected = app.midiDevices();
    const auto wanted = in.getDevice();
    const auto count = connected.size();
    const bool missing = wanted.isNotEmpty() && ! connected.contains (wanted);
    if (missing)
        connected.add (wanted);
    juce::StringArray listed;
    for (int i = 1; i < device->getNumItems(); ++i)
        listed.add (device->getItemText (i));
    if (device->getNumItems() == 0 || listed != connected)
    {
        device->hidePopup();        // it would choose by numbers that now mean others
        device->clear (juce::dontSendNotification);
        device->addItem ("all devices", 1);
        device->addItemList (connected, 2);
    }
    device->setSelectedId (wanted.isEmpty() ? 1 : connected.indexOf (wanted) + 2, juce::dontSendNotification);
    midiChannel->setSelectedItemIndex (juce::roundToInt (in.param ("channel")->get()), juce::dontSendNotification);

    info = count == 0 ? String ("no MIDI device is connected") : String (count) + (count == 1 ? " device connected" : " devices connected");
    if (missing && count > 0)
        info = "this device is not connected";
}

void NodeView::updateMeters()
{
    auto* p = proc();
    if (p == nullptr)
        return;

    peak = p->outPeak.exchange (0);
    if (! pedals.empty())
        peak = pedals.back()->lastPeak();       // what leaves the board
    shownOut = juce::jmax (peak, shownOut * 0.85f);
    p->inPeak = 0;
    if (monitor != nullptr)
        monitor->update (p->lastMidi, peak > 0.1f);
    else
        meter.update (peak);
    if (record != nullptr)
        refreshRecorder();
    else if (midiButton != nullptr)
        refreshLooper();
    else if (spectrum != nullptr && ! collapsed)
        refreshSpectrum();

    if (auto* out = dynamic_cast<OutputProcessor*> (p))
    {
        limitFrames = out->limiting.exchange (false) ? 20 : juce::jmax (0, limitFrames - 1);
        meter.setLabel (limitFrames > 0 ? "LIM" : "out");
    }
}

static String minutes (double seconds)
{
    const auto s = juce::roundToInt (seconds);
    return String (s / 60) + ":" + String (s % 60).paddedLeft ('0', 2);
}

void NodeView::refreshRecorder()
{
    auto* r = dynamic_cast<RecorderProcessor*> (proc());
    if (r == nullptr)
        return;
    const bool running = r->isRecording();
    record->setButtonText (running ? "STOP" : "REC");
    record->setToggleState (running, juce::dontSendNotification);
    record->setEnabled (! r->isSaving());
    saveTake->setEnabled (r->hasTake() && ! r->isSaving());
    discard->setEnabled (r->hasTake() && ! r->isSaving());
    recordings->setEnabled (! running);
    recordings->setButtonText (theme::shorten (r->folder.getFileName(), 18));
    recordings->setTooltip ("Recordings go to " + r->folder.getFullPathName() + ". Click to change");
    if (const auto now = r->status(), problem = r->errorText(); now != info || problem != error)
    {
        info = now;
        error = problem;
        setTooltip (error);
        repaint();
    }

    if (++listPoll % 15 == 1)
    {
        recordings::refresh();
        if (const auto message = recordings::takeMessage(); message.isNotEmpty())
            app.say (message);
    }
    const auto& items = recordings::latest();
    for (size_t i = 0; i < list.size(); ++i)
    {
        auto& row = list[i];
        const bool used = i < items.size();
        if (listGeneration != recordings::generation())
        {
            row.file = used ? items[i].file : juce::File();
            if (! used)
                row.name->setButtonText (i == 0 ? "no recordings yet" : "");
        }
        row.name->setEnabled (used);
        row.convert->setVisible (used && ! collapsed);
        if (! used)
        {
            row.name->setToggleState (false, juce::dontSendNotification);
            row.name->setTooltip ({});
            continue;
        }
        const bool plays = app.engine.player.isPlaying() && app.engine.player.getFile() == row.file;
        row.name->setButtonText (theme::shorten (items[i].name, 21) + " " + minutes (plays ? app.engine.player.seconds() : items[i].seconds));
        row.name->setToggleState (plays, juce::dontSendNotification);
        row.name->setTooltip ((plays ? "Stop " : "Play ") + row.file.getFileName());
        row.name->setEnabled (recordings::progress (row.file.withFileExtension ("wav")) < 0);       // it is about to be replaced
        const bool isMp3 = items[i].isMp3, mine = row.file == r->lastFile() && r->isSaving();
        const auto progress = recordings::progress (row.file);
        row.convert->setButtonText (isMp3 ? "show" : progress >= 0 ? String (juce::roundToInt (progress * 100)) + "%" : "to mp3");
        row.convert->setTitle (isMp3 ? "Show file" : "Convert to MP3");
        row.convert->setTooltip (isMp3 ? "Show the MP3 in its folder" : "Makes an MP3 with the description of the rig. The WAV goes to the trash");
        row.convert->setEnabled (! mine && progress < 0);
    }
    listGeneration = recordings::generation();
}

void NodeView::playOrStop (const juce::File& file)
{
    auto& player = app.engine.player;
    if (player.isPlaying() && player.getFile() == file)
        player.stop();
    else if (const auto problem = app.host.play (file); problem.isNotEmpty())
        app.say (problem);
    refreshRecorder();
}

/** From the list: the MP3 is shown, a WAV becomes one. */
void NodeView::convert (const juce::File& file)
{
    auto* r = dynamic_cast<RecorderProcessor*> (proc());
    if (r == nullptr)
        return;
    if (file.hasFileExtension ("mp3"))
        file.revealToUser();
    else if (app.engine.player.stop (file); file == r->lastFile())
        r->save();
    else
        recordings::convert (file, r->param ("trim")->on(), juce::Decibels::decibelsToGain (r->param ("threshold")->get()));
    refreshRecorder();
}

//==============================================================================
void NodeView::refreshSpectrum()
{
    auto* p = dynamic_cast<SpectrumProcessor*> (proc());
    if (p == nullptr)
        return;
    spectrum->update (*p);
    if (const auto now = spectrum->caption(); now != info)
    {
        info = now;
        repaint (card().withY (headerHeight + 2).withHeight (20));
    }
}

void NodeView::buildLooper()
{
    using L = LooperProcessor;
    const auto channels = dynamic_cast<L*> (proc())->channels;
    loopButtons.assign (L::numActions, nullptr);
    const auto button = [this] (int action, const String& name)
    {
        auto& b = make<juce::TextButton>();
        b.setTitle (name);
        b.onClick = [this, action]
        {
            auto* looper = dynamic_cast<L*> (proc());
            if (looper == nullptr)
                return;
            if (! assigning)
            {
                const bool selects = action >= L::selectFirst && action < L::selectedFirst;
                if (action == L::toggleClick || (selects && looper->param ("live")->get() > 1.5f))
                    app.engine.beginEdit();         // selecting a channel is only a step for undo if it changes this
                if (action == L::toggleClick)
                {
                    looper->switchClick();          // at once, and also without a device
                    canvas.edited();
                }
                else
                    looper->press (action);
            }
            else if (looper->learns() == action)        // again: no MIDI for this button
            {
                looper->learn (-1);
                looper->setKey (action, -1);
            }
            else
                looper->learn (action);
            refreshLooper();
        };
        b.onStateChange = [] {};
        loopButtons[(size_t) action] = &b;
        return &b;
    };

    for (int i = 0; i < channels; ++i)
    {
        const String n (i + 1);
        // The buttons are above the tracks, or they would move away when a track is added.
        auto* select = channels > 1 ? button (L::selects (i), "Select channel") : nullptr;
        auto* record = button (L::actionOf (i, L::record), "Record loop");
        auto* play = button (L::actionOf (i, L::play), "Play loop");
        auto* clear = button (L::actionOf (i, L::clear), "Clear loop");
        auto& mode = choice (("mode" + n).toRawUTF8());
        mode.setTooltip ("Recording again in this channel\noverdub: adds to its lowest track\noverwrite: replaces that part of it\novertrack: makes a new track that plays along");
        Row row { {}, {}, 0 };
        if (select != nullptr)
            row.items.push_back ({ select, 34 });
        for (auto* b : { record, play, clear })
            row.items.push_back ({ b, 0 });
        row.items.push_back ({ &mode, 102 });
        rows.push_back (row);
        rows.push_back ({ { { &slider (("level" + n).toRawUTF8()), 0 } }, {}, 1 });
        auto& display = make<LoopDisplay> (i);
        display.onRemove = [this] (int slot) { if (auto* l = dynamic_cast<L*> (proc())) l->removeTrack (slot); };
        display.onDrag = [this, &display] (int slot, const juce::MouseEvent& e) { dragTrack (slot, display, e, false); };
        display.onDrop = [this, &display] (int slot, const juce::MouseEvent& e) { dragTrack (slot, display, e, true); };
        display.onOther = [this] (const juce::MouseEvent& e) { mouseDown (e.getEventRelativeTo (this)); };
        loops.push_back (&display);
        loopRows.push_back (rows.size());
        rows.push_back ({ { { &display, 0 } }, {}, 8, LoopDisplay::trackHeight });
    }

    auto& live = choice ("live");
    live.setTooltip (channels > 1 ? "Where your guitar is heard while you play: through the output of the channel whose number is selected.\nOff if it also reaches the output another way"
                                  : "Passes your guitar on, as when nothing is recorded.\nOff if it also reaches the output another way");
    rows.push_back ({ { { &live, 0 } }, "live", 2 });
    auto& starts = choice ("start");
    starts.setTooltip ("When you press rec in a channel that is silent: recording starts at once, or some bars later, so that you can get ready.\nYou hear them as clicks. Press rec again to cancel");
    rows.push_back ({ { { &starts, 0 } }, "start", 2 });
    auto& snap = choice ("snap");
    snap.setTooltip ("Recordings begin and end at the closest beat: what was played after it is cut off.\nThe first recording sets the beat, unless the click is always on");
    auto* clicking = button (L::toggleClick, "Click on or off");
    auto& clicks = choice ("clicks");
    clicks.setTooltip ("When the click begins.\nFrom first rec: the beat and the click begin when you press rec, and stop with the loops.\nAlways: recordings join the click that is already going.\nWith a click, or bars counted before rec, loops are always whole beats long");
    auto& click = slider ("click", false);
    click.setTooltip ("How loud the click is. It leaves through port C, or with loop 1 if nothing is connected there");
    rows.push_back ({ { { &snap, 126 }, { clicking, 0 } }, "snap", 2 });
    rows.push_back ({ { { &clicks, 126 }, { &click, 0 } }, "click", 4 });
    auto* all = button (L::stopAll, "Stop or play all loops");
    auto& save = make<juce::TextButton> ("save wav");
    save.setTooltip ("Saves each track in the folder for recordings. Otherwise they are gone when NamRig is closed");
    save.onClick = [this] { saveLoops(); };
    midiButton = &make<juce::TextButton> ("midi");
    midiButton->setTitle ("MIDI control");
    midiButton->setTooltip ("Choose which pedals of a MIDI device press these buttons");
    midiButton->onClick = [this]
    {
        assigning = ! assigning;
        if (auto* looper = dynamic_cast<L*> (proc()))
            looper->learn (-1);
        refreshLooper();
    };
    rows.push_back ({ { { all, 0 }, { &save, 0 }, { midiButton, 60 } }, {}, 2 });
    if (channels > 1)
    {
        // Only while pedals are assigned: with the mouse, each channel has its own buttons.
        pedalRows = rows.size();
        auto* record = button (L::onSelected (L::record), "Record in the selected channel");
        auto* play = button (L::onSelected (L::play), "Stop or play the selected channel");
        auto* clear = button (L::onSelected (L::clear), "Clear the selected channel");
        auto* next = button (L::nextChannel, "Select the next channel");
        rows.push_back ({ { { record, 0 }, { play, 0 } }, {}, 0, rowHeight, true });
        rows.push_back ({ { { clear, 0 }, { next, 0 } }, {}, 4, rowHeight, true });
    }
}

void NodeView::refreshLooper()
{
    using L = LooperProcessor;
    auto* p = dynamic_cast<L*> (proc());
    if (p == nullptr)
        return;
    for (auto* c : owned)
        if (auto* box = dynamic_cast<juce::ComboBox*> (c))
            box->setSelectedItemIndex ((int) p->param (box->getProperties()["param"].toString())->get(), juce::dontSendNotification);

    bool anySounds = false, fits = true;
    juce::String keys;
    for (int i = 0; i < p->channels; ++i)
    {
        auto& display = *loops[(size_t) i];
        display.update (*p);
        auto& height = rows[loopRows[(size_t) i]].height;
        fits = fits && height == display.wantedHeight();
        height = display.wantedHeight();
        const auto state = p->show (i).state;
        const auto mode = (L::Mode) juce::roundToInt (p->param ("mode" + String (i + 1))->get());
        const bool records = state == L::State::recording || state == L::State::waiting || state == L::State::dubbing;
        const bool sounds = records || state == L::State::playing || state == L::State::closing;
        anySounds = anySounds || sounds;
        const auto set = [&] (int action, const String& text, const String& tip, bool on, bool enabled)
        {
            auto& b = *loopButtons[(size_t) action];
            if (! assigning)
            {
                b.setButtonText (text);
                b.setToggleState (on, juce::dontSendNotification);
            }
            b.setTooltip (tip);
            b.setEnabled (assigning || enabled);
        };
        const bool empty = state == L::State::empty;
        set (L::actionOf (i, L::record), records ? "end" : empty || mode == L::Mode::overtrack ? "rec" : mode == L::Mode::overwrite ? "over" : "dub",
             display.waits() ? "Cancels the recording before it begins" : records ? "Ends the recording, and the loop goes on playing" : empty ? "Records a loop" : mode == L::Mode::overtrack ? "Records another track"
                     : mode == L::Mode::overwrite ? "Records over the lowest track, in place of it" : "Records another layer on the lowest track", records, true);
        set (L::actionOf (i, L::play), sounds ? "stop" : "play", sounds ? "Stops this channel" : "Plays this channel", false, ! empty);
        set (L::actionOf (i, L::clear), "clear", "Removes all tracks of this channel", false, ! empty);
        if (p->channels > 1)
            set (L::selects (i), String (i + 1), "Your guitar goes through the output of channel " + String (i + 1), p->selectedChannel() == i, true);
    }
    for (size_t i = pedalRows; pedalRows > 0 && i < pedalRows + 2; ++i)
    {
        fits = fits && rows[i].hidden != assigning;
        rows[i].hidden = ! assigning;
        for (auto& [c, w] : rows[i].items)
            c->setVisible (assigning && ! collapsed);
    }
    if (! fits)
        fitHeight();
    auto& all = *loopButtons[(size_t) L::stopAll];
    if (! assigning)
    {
        all.setButtonText (anySounds ? "stop all" : "play all");
        all.setToggleState (false, juce::dontSendNotification);
    }
    all.setTooltip (anySounds ? "Stops all loops" : "Plays all loops");
    all.setEnabled (assigning || p->hasLoops());

    auto& clicking = *loopButtons[(size_t) L::toggleClick];
    if (! assigning)
    {
        clicking.setButtonText (p->clicks() ? "click on" : "click off");
        clicking.setToggleState (p->clicks(), juce::dontSendNotification);
    }
    clicking.setTooltip ("Turns the click on or off");
    const auto choices = String (p->selectedChannel()) + " " + String (p->param ("live")->get()) + " " + String ((int) p->clicks());
    if (choices != looperChoices && looperChoices.isNotEmpty())
        canvas.edited();        // maybe by a pedal. They are saved with the rig
    looperChoices = choices;

    for (int i = 0; i < L::numActions; ++i)
    {
        if (loopButtons[(size_t) i] == nullptr)
            continue;
        if (i >= L::selectedFirst && i <= L::nextChannel)
            loopButtons[(size_t) i]->setTooltip (loopButtons[(size_t) i]->getTitle());
        const auto name = MidiFeed::nameOf (p->keyFor (i));
        keys << name << " ";
        if (assigning)
        {
            auto& b = *loopButtons[(size_t) i];
            static constexpr const char* selected[] = { "selected rec: ", "selected stop: ", "selected clear: ", "next channel: ", "click: " };
            const auto prefix = String (i >= L::selectedFirst ? selected[i - L::selectedFirst] : "");
            auto key = name;
            const auto tooLong = [&] { return (float) (prefix + key).length() * theme::cell() > (float) b.getWidth() - 4; };
            if (tooLong())      // "n36/10", and all of it in the tooltip
                key = key.substring (0, 1) + key.retainCharacters ("0123456789/");
            if (tooLong())
                key = key.upToFirstOccurrenceOf ("/", false, false);
            b.setButtonText (prefix + (p->learns() == i ? String ("?") : key.isEmpty() ? String ("-") : key));
            b.setToggleState (p->learns() == i, juce::dontSendNotification);
        }
        if (name.isNotEmpty())
            loopButtons[(size_t) i]->setTooltip (loopButtons[(size_t) i]->getTooltip() + " (MIDI " + name + ")");
    }
    midiButton->setToggleState (assigning, juce::dontSendNotification);
    if (keys != midiKeys)
    {
        if (midiKeys.isNotEmpty() && assigning)
            canvas.edited();
        midiKeys = keys;
    }

    String now;
    if (assigning)
    {
        const auto devices = app.midiDevices ? app.midiDevices() : juce::StringArray();
        now = devices.isEmpty() ? "no MIDI device is connected" : p->learns() >= 0 ? "now press a pedal, pad or key" : "click a button to assign it";
    }
    else
    {
        now = {};
        if (p->beatNow() >= 0)
        {
            now = p->countsDown() > 0 ? "count " : "beat ";
            for (int i = 0; i < 4; ++i)
                now << utf (i == p->beatNow() ? "●" : "○") << " ";
            now << " ";
        }
        if (const int left = p->countsDown(); left > 0)
            now << "starts in " << left << (left == 1 ? " beat" : " beats");
        else
            now << String (p->tempo(), 1) << " bpm" << (p->beatNow() >= 0 ? "" : p->hasLoops() ? ", the beat starts with play" : ", beat 1 starts with rec");
    }
    if (const auto problem = p->errorText(); now != info || problem != error)
    {
        info = now;
        error = problem;
        setTooltip (error);
        repaint (card().withHeight (headerHeight + 22));
    }
}

bool NodeView::hasGrown() const
{
    return ! collapsed && ((pedalRows > 0 && assigning)
        || std::any_of (loops.begin(), loops.end(), [] (auto* l) { return l->getHeight() > LoopDisplay::trackHeight; }));
}

int NodeView::channelAt (juce::Point<int> at) const
{
    if (card().contains (at))
        for (size_t i = 0; i < loops.size(); ++i)
            if (at.y >= loopButtons[(size_t) LooperProcessor::actionOf ((int) i, LooperProcessor::record)]->getY() - 4 && at.y < loops[i]->getBottom() + 4)
                return (int) i;
    return -1;
}

void NodeView::dragTrack (int slot, LoopDisplay& from, const juce::MouseEvent& e, bool drop)
{
    const auto at = e.getEventRelativeTo (this).getPosition();
    const bool back = from.getLocalBounds().contains (e.getPosition()) && from.slotAt (e.y) == slot;      // where it already is
    const auto to = back ? -1 : channelAt (at);
    if (! drop)
    {
        if (draggedTrack == nullptr)
        {
            draggedTrack = std::make_unique<juce::ImageComponent>();
            const auto row = from.getLocalBounds().withHeight (LoopDisplay::trackHeight).withY (e.getMouseDownY() / LoopDisplay::trackHeight * LoopDisplay::trackHeight);
            draggedTrack->setImage (from.createComponentSnapshot (row, true, 2.0f));
            draggedTrack->setSize (row.getWidth(), row.getHeight());
            draggedTrack->setInterceptsMouseClicks (false, false);
            draggedTrack->setAlpha (0.75f);
            addAndMakeVisible (*draggedTrack);
        }
        draggedTrack->setCentrePosition (from.getBounds().getCentreX(), at.y);
    }
    else
    {
        draggedTrack.reset();
        if (auto* p = dynamic_cast<LooperProcessor*> (proc()); p != nullptr && to >= 0)
            p->moveTrack (slot, to);
    }
    for (auto* l : loops)
        l->setTarget (! drop && l->channel == to);
}

void NodeView::saveLoops()
{
    auto* p = dynamic_cast<LooperProcessor*> (proc());
    if (p == nullptr)
        return;
    juce::Array<juce::File> written;
    const auto problem = p->saveLoops (RecorderProcessor::folder, describeRig (app.engine, id), written);
    recordings::refresh (true);
    app.say (problem.isNotEmpty() ? (written.isEmpty() ? problem : problem + ". The others are saved") : "Saved " + String (written.size()) + (written.size() == 1 ? " loop" : " loops") + " in " + RecorderProcessor::folder.getFileName());
}

void NodeView::chooseRecordings()
{
    chooser = std::make_unique<juce::FileChooser> ("Folder for recordings", RecorderProcessor::folder);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& c)
    {
        if (c.getResult() != juce::File())
            app.setRecordings (c.getResult());
        canvas.refreshNodes();
    });
}

void NodeView::setSelected (bool s)
{
    if (selected != s)
    {
        selected = s;
        // The header is inverted while selected, so its buttons need the other colour.
        for (auto* b : { &close, &power, &change, &moveLeft, &moveRight, &direction })
            b->getProperties().set ("inverted", s);
        repaint();
    }
}

//==============================================================================
int NodeView::portOffset (bool input, int port) const
{
    const auto* p = proc();
    if (p == nullptr)
        return 0;
    if (p->kind == "output")        // left, both, right: the main one in the middle
        port = port == 0 ? 1 : port == 1 ? 0 : 2;
    const auto count = juce::jmax (1, input ? p->numInPorts : p->numOutPorts);
    return getHeight() * (2 * port + 1) / (2 * count);
}

/** What is connected there, in a few words. */
String NodeView::neighbourAt (bool input, int port) const
{
    for (auto& c : app.engine.getCables())
    {
        if (input ? c.dst != id || c.dstPort != port : c.src != id || c.srcPort != port)
            continue;

        const auto channels = [] (int l, int r)
        {
            const auto name = [] (int n) { return n < 0 ? String ("-") : String (n + 1); };
            return l == r ? name (l) : name (l) + "/" + name (r);
        };
        const auto* p = app.engine.get (input ? c.src : c.dst);
        if (auto* in = dynamic_cast<const InputProcessor*> (p))
            return "input " + channels (in->left, in->right);
        if (auto* out = dynamic_cast<const OutputProcessor*> (p))
            return (out->device.isEmpty() ? String ("output") : out->device) + " "
                 + channels (c.dstPort == 2 ? out->right : out->left, c.dstPort == 1 ? out->left : out->right);
        if (p != nullptr)
            return p->displayName();
    }
    return "-";
}

juce::Point<int> NodeView::portPosition (bool input, int port) const
{
    return getPosition() + juce::Point<int> (input ? overhang : getWidth() - overhang, portOffset (input, port));
}

int NodeView::portAt (juce::Point<int> local, bool input) const
{
    auto* p = proc();
    if (p == nullptr || isPedal())
        return -1;
    int nearest = -1, best = isNode() ? 11 : 13;       // the middle of a node is for moving it
    for (int i = 0; i < (input ? p->numInPorts : p->numOutPorts); ++i)
        if (const auto d = local.getDistanceFrom ({ input ? overhang : getWidth() - overhang, portOffset (input, i) }); d < best)
        {
            nearest = i;
            best = d;
        }
    return nearest;
}

/** Tells apart the ports of a block; empty if there is only one. */
String NodeView::portLabel (bool input, int port) const
{
    const auto* p = proc();
    if (isPedal() || (input ? p->numInPorts : p->numOutPorts) < 2)
        return {};
    if (p->kind == "output")
        return port == 0 ? "LR" : port == 1 ? "L" : "R";
    if (p->kind == "split")
        return port == 0 ? "A" : "B";
    if (const auto* looper = dynamic_cast<const LooperProcessor*> (p); looper != nullptr && ! input && port == looper->clickPort)
        return "C";
    if (dynamic_cast<const SwitchProcessor*> (p) != nullptr)
    {
        const auto keys = app.engine.switchKeys (id);
        return keys.isEmpty() ? String ("-") : keys.substring (port, port + 1);
    }
    return String (port + 1);
}

void NodeView::paintCollapsed (juce::Graphics& g)
{
    auto* p = proc();
    const auto c = card();
    const auto ink = selected ? theme::paper() : theme::ink();
    const auto dim = ink.withAlpha (0.5f);
    if (selected)
    {
        g.setColour (theme::select());
        g.fillRoundedRectangle (c.toFloat().reduced (0.5f), theme::radius);
    }
    g.setColour (selected ? theme::select() : theme::line());
    theme::frame (g, c, selected);

    auto text = c.reduced (margin, 0);
    const auto* sw = dynamic_cast<SwitchProcessor*> (p);
    if (selected && (mute != nullptr || ! positions.isEmpty()))      // the buttons need the usual colour behind them
    {
        g.setColour (theme::paper());
        g.fillRoundedRectangle ((mute != nullptr ? mute->getBounds() : positions.getFirst()->getBounds().getUnion (positions.getLast()->getBounds())).expanded (2).toFloat(), theme::radius);
    }
    if (mute != nullptr)
        text.removeFromRight (muteWidth + 8);
    for (const bool input : { true, false })
    {
        if (sw != nullptr && sw->choosesInput == input)
        {
            input ? text.removeFromLeft (square + 8) : text.removeFromRight (square + 8);     // its buttons
            continue;
        }
        int widest = 0;
        for (int i = 0; i < (input ? p->numInPorts : p->numOutPorts); ++i)
        {
            const auto label = portLabel (input, i);
            const juce::Rectangle<int> row (c.getX(), portOffset (input, i) - portPitch / 2, c.getWidth(), portPitch);
            g.setColour (ink);
            if (input)
                theme::text (g, label, (float) text.getX(), row);
            else
                theme::textRight (g, label, (float) text.getRight(), row);
            widest = juce::jmax (widest, label.length());
        }
        if (widest > 0)
        {
            const auto w = juce::roundToInt (theme::cell() * (float) (widest + 1));
            input ? text.removeFromLeft (w) : text.removeFromRight (w);
        }
    }

    // The file is more telling than "NAM". A block that is off has a dim name.
    const auto name = (error.isNotEmpty() ? "! " : "") + (p->kind == "nam" || p->kind == "cab" ? p->displayName() : p->displayName().toUpperCase());
    g.setColour (p->isOff() ? dim : selected ? theme::paper() : error.isNotEmpty() ? theme::alert() : theme::title());
    theme::text (g, theme::shorten (name, (int) ((float) text.getWidth() / theme::cell())), (float) text.getX(), text, theme::fontSize, true);
}

void NodeView::paint (juce::Graphics& g)
{
    auto* p = proc();
    if (p == nullptr)
        return;

    const auto c = card();
    const auto f = c.toFloat().reduced (0.5f);
    if (isNode())
    {
        g.setColour (theme::paper());
        g.fillEllipse (f);
        const auto thickness = theme::rule() * (selected ? 2.0f : 1.0f);
        g.setColour (selected ? theme::select() : theme::line());
        g.drawEllipse (f.reduced (thickness / 2), thickness);
        // Filled like a port when something is connected.
        const auto dot = f.withSizeKeepingCentre (12, 12);
        g.setColour (canvas.isPortUsed (id, true, 0) ? theme::signal() : theme::line());
        canvas.isPortUsed (id, true, 0) ? g.fillEllipse (dot) : g.drawEllipse (dot, theme::rule());
        return;
    }
    g.setColour (theme::paper());
    g.fillRoundedRectangle (f, theme::radius);

    const auto header = c.withHeight (headerHeight);
    if (collapsed)
    {
        paintCollapsed (g);
    }
    else
    {
        if (selected)
        {
            juce::Path top;
            top.addRoundedRectangle (f.getX(), f.getY(), f.getWidth(), (float) headerHeight, theme::radius, theme::radius, true, true, false, false);
            g.setColour (theme::select());
            g.fillPath (top);
        }

        g.setColour (selected ? theme::paper() : theme::title());
        const auto beside = ! isPedal() ? 2.0f * theme::extra() : 0.0f;       // the ports are larger
        const auto name = p->kind == "nam" ? String ("NAM") : p->kind == "cab" ? String ("CAB") : p->displayName().toUpperCase();
        theme::text (g, theme::shorten (name, isPedal() ? 19 : 27), (float) c.getX() + margin + beside, header, theme::fontSize, true);

        g.setColour (selected ? theme::select() : theme::line());
        theme::fill (g, (float) c.getX(), (float) headerHeight, (float) c.getWidth(), theme::rule());
        theme::frame (g, c, selected);

        const auto line = c.reduced (margin, 0).withY (headerHeight + 3).withHeight (18);
        g.setColour (error.isEmpty() ? theme::dim() : theme::alert());
        theme::text (g, theme::shorten (error.isEmpty() ? info : "! " + error, 35), (float) line.getX(), line);

        g.setColour (theme::dim());
        for (auto& r : rows)
            if (r.label.isNotEmpty())
                theme::text (g, r.label, (float) line.getX() + beside, r.items[0].first->getBounds());

    }

    if (! pedals.empty() && ! collapsed)
    {
        // The signal runs through the row: ──[+]──[pedal]──[+]──
        g.setColour (theme::signal());
        if (vertical)
        {
            // From the port up to the first "+", down the column, and back up to the other port.
            const auto first = plus[0]->getBounds().getCentre(), last = plus[(int) pedals.size()]->getBounds().getCentre();
            const auto middle = getHeight() / 2, w = juce::roundToInt (theme::rule()), in = c.getX() + 3, out = c.getRight() - 3 - w;
            g.fillRect (c.getX(), middle, 3, w);
            g.fillRect (in, first.y, w, middle - first.y + w);
            g.fillRect (in, first.y, first.x - in, w);
            g.fillRect (first.x, first.y, w, last.y - first.y);
            g.fillRect (last.x, last.y, out - last.x, w);
            g.fillRect (out, middle, w, last.y - middle + w);
            g.fillRect (out, middle, 3 + w, w);
        }
        else
            theme::fill (g, (float) c.getX(), (float) plus[0]->getBounds().getCentreY(), (float) c.getWidth(), theme::rule());
        g.setColour (theme::paper());
        for (auto* b : plus)
            if (b->isVisible())
                g.fillRect (b->getBounds());
    }

}

void NodeView::paintOverChildren (juce::Graphics& g)
{
    const auto* p = proc();
    if (p == nullptr || isPedal())
        return;
    for (const bool input : { true, false })
        for (int i = 0; i < (input ? p->numInPorts : p->numOutPorts); ++i)
        {
            const auto at = juce::Point<int> (input ? overhang : getWidth() - overhang, portOffset (input, i)).toFloat();
            const bool hover = hoverPort == i && hoverIsInput == input;
            const auto size = (float) portRadius + (collapsed ? theme::firm() : juce::jmin (2.5f, 2 * theme::extra()));      // collapsed, they are close together
            const auto r = size + (hover ? 2.0f : 0.0f);
            const auto dot = Rectangle<float> (r * 2, r * 2).withCentre (at);
            const bool used = canvas.isPortUsed (id, input, i);
            const auto inside = used || hover ? theme::signal() : theme::paper(), edge = used || hover ? theme::signal() : theme::line();
            const auto thickness = juce::jmin (3.0f, theme::rule());
            if (p->isMidi (input, i))       // square
            {
                const auto box = dot.reduced (0.5f);
                g.setColour (inside);
                g.fillRect (box);
                g.setColour (edge);
                g.drawRect (box, thickness);
            }
            else
            {
                g.setColour (inside);
                g.fillEllipse (dot);
                g.setColour (edge);
                g.drawEllipse (dot, thickness);
            }

            if (const auto label = collapsed ? String() : portLabel (input, i); label.length() == 1)
            {
                g.setColour (theme::dim());
                const Rectangle<int> above (0, (int) at.y - 24, getWidth(), 12);
                input ? theme::text (g, label, 2, above) : theme::textRight (g, label, (float) getWidth() - 2, above);
            }
        }
}

//==============================================================================
void NodeView::mouseMove (const juce::MouseEvent& e)
{
    const auto out = portAt (e.getPosition(), false), in = portAt (e.getPosition(), true);
    const auto port = out >= 0 ? out : in;
    if (port != hoverPort || hoverIsInput != (out < 0))
    {
        hoverPort = port;
        hoverIsInput = out < 0;
        setMouseCursor (port >= 0 ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void NodeView::mouseExit (const juce::MouseEvent&)
{
    if (hoverPort >= 0)
    {
        hoverPort = -1;
        repaint();
    }
}

void NodeView::mouseDown (const juce::MouseEvent& e)
{
    dragging = draggingCable = false;
    previousPress = lastPress;
    lastPress = e.eventTime;
    canvas.select (id);
    beginDragAutoRepeat (16);       // keeps scrolling while the pointer rests at the edge

    if (e.mods.isPopupMenu())
    {
        canvas.showNodeMenu (id);
        return;
    }

    const auto out = portAt (e.getPosition(), false), in = portAt (e.getPosition(), true);
    if (out >= 0 || in >= 0)
    {
        draggingCable = true;
        canvas.startCable (id, out < 0, out >= 0 ? out : in);
        return;
    }
    grabbedAt = e.getPosition();
}

void NodeView::mouseDrag (const juce::MouseEvent& e)
{
    const auto pointer = e.getEventRelativeTo (&canvas).getPosition();

    if (draggingCable)
    {
        canvas.follow (pointer);
        canvas.moveCable (canvas.toSurface (pointer));
        return;
    }
    if (e.mods.isPopupMenu() || (! dragging && (float) e.getDistanceFromDragStart() * canvas.getZoom() < 4))
        return;
    if (isPedal())      // dragging along the row changes the order
    {
        canvas.follow (pointer);
        const auto* row = dynamic_cast<NodeView*> (getParentComponent());
        const auto slot = row->slotAt (canvas.toSurface (pointer) - row->getPosition(), id);
        if (slot != app.engine.pedalIndex (id))
        {
            if (! dragging)
                app.engine.beginEdit();
            dragging = true;
            app.engine.movePedal (id, slot);
        }
        return;
    }
    if (! dragging)
    {
        dragging = true;
        app.engine.beginEdit();
    }

    // Keep the grabbed point under the mouse. Not e.getMouseDownPosition(): that is relative
    // to where the block is now, so it changes while the block moves.
    canvas.follow (pointer);
    canvas.moveNode (*this, canvas.toSurface (pointer) - grabbedAt);
}

void NodeView::mouseUp (const juce::MouseEvent& e)
{
    if (draggingCable)
        canvas.finishCable (getPosition() + e.getPosition());
    else if (dragging)
        canvas.edited();
    dragging = draggingCable = false;
}

void NodeView::mouseDoubleClick (const juce::MouseEvent& e)
{
    // JUCE also reports the third click, and clicks that began on something else, such as a
    // button after which this block moved under the pointer.
    if (previousPress == juce::Time() || (lastPress - previousPress).inMilliseconds() > juce::MouseEvent::getDoubleClickTimeout())
        return;
    lastPress = {};
    if (! isNode() && (collapsed || e.y < headerHeight) && portAt (e.getPosition(), true) < 0 && portAt (e.getPosition(), false) < 0)
        canvas.toggleCollapsed (id);
}

//==============================================================================
void NodeView::loadFile (const juce::File& f)
{
    app.engine.beginEdit();
    if (auto* nam = dynamic_cast<NamProcessor*> (proc()))
        nam->load (f);
    else if (auto* cab = dynamic_cast<CabProcessor*> (proc()))
        cab->load (f);
    refresh();
    canvas.edited();
}

void NodeView::step (int by)
{
    auto* nam = dynamic_cast<NamProcessor*> (proc());
    auto* cab = dynamic_cast<CabProcessor*> (proc());
    const auto current = nam != nullptr ? nam->getFile() : cab != nullptr ? cab->file : juce::File();
    const auto files = app.library.siblingsOf (current);

    if (files.empty())
    {
        app.say ("Nothing to step through: add this file's folder to the library, or choose a file first");
        return;
    }

    const auto it = std::find (files.begin(), files.end(), current);
    const auto n = (int) files.size();
    const auto at = it == files.end() ? 0 : ((int) (it - files.begin()) + by + n) % n;
    loadFile (files[(size_t) at]);
}

void NodeView::showFileMenu (bool impulse)
{
    juce::PopupMenu menu, folder;
    String title;
    std::vector<juce::File> files;
    int folders = 0;
    const auto entries = app.library.getEntries();
    const auto current = dynamic_cast<NamProcessor*> (proc()) != nullptr ? dynamic_cast<NamProcessor*> (proc())->getFile()
                                                                         : dynamic_cast<CabProcessor*> (proc())->file;
    const auto flush = [&]
    {
        if (folder.getNumItems() > 0)
        {
            menu.addSubMenu (title, folder);
            ++folders;
        }
        folder.clear();
    };

    for (auto& e : entries)
    {
        if (e.isImpulse != impulse)
            continue;
        if (e.folder != title)
        {
            flush();
            title = e.folder;
        }
        files.push_back (e.file);
        folder.addItem ((int) files.size(), e.name, true, e.file == current);
    }

    if (folders == 0 && folder.getNumItems() > 0)
        menu = folder;      // a single folder needs no submenu
    else
        flush();

    if (files.empty())
        menu.addItem (-2, "library is empty: add a folder on the left", false);
    menu.addSeparator();
    menu.addItem (-1, "Browse...");

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (fileButton).withMaximumNumColumns (1),
                        [safe = SafePointer<NodeView> (this), files, impulse] (int chosen)
    {
        if (safe == nullptr || chosen == 0)
            return;
        if (chosen > 0)
            safe->loadFile (files[(size_t) chosen - 1]);
        else
            safe->canvas.browse (impulse, [safe] (const juce::File& f)
            {
                if (safe != nullptr)
                    safe->loadFile (f);
            });
    });
}
