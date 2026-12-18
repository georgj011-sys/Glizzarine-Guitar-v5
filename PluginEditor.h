#pragma once

#include "PluginProcessor.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <vector>

namespace Pal
{
    const juce::Colour ink (0xfff0e4cc), faint (0xffb5ab99), amber (0xfff0b860), tickOff (0xff6a5c4c), dark (0xff0c0a08), key (0xff2d2722), keyEdge (0xff51463b),
                       strip (0xff14110e), line (0xff54473a), cream (0xffe9d5a8), creamInk (0xff1b1713), burnt (0xff42362b), glow (0xffe29a4c);
}

inline juce::Font uiFont (float h, bool bold = false) { return juce::Font (juce::FontOptions ("Bahnschrift", h, bold ? juce::Font::bold : juce::Font::plain)); }

class HollowLook : public juce::LookAndFeel_V4
{
public:
    HollowLook();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end, juce::Slider&) override;
    juce::Font getPopupMenuFont() override { return uiFont (16.0f); }
};

// one knob with its name and value
class Knob : public juce::Component
{
public:
    Knob (HollowProcessor& p, int controlIndex, int diameter, float nameSize);
    void resized() override;
    void paint (juce::Graphics&) override;
    juce::Slider slider;
private:
    const gz::Control& info; int size; float nameHeight;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> link;
};

class FlatButton : public juce::Button
{
public:
    enum Style { Plain, Key, Segment };
    FlatButton (const juce::String& text, Style s) : juce::Button (text), style (s) { setButtonText (text); setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    void paintButton (juce::Graphics&, bool over, bool down) override;
    float progress = 0.0f;                            // Learn fills up while it listens
private:
    Style style;
};

// "<  Halo  >"
class Chooser : public juce::Component
{
public:
    Chooser (HollowProcessor& p, const juce::String& paramID);
    void resized() override;
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    std::function<void (int)> onChange;
    int index() const { return current; }
private:
    void set (int i);
    juce::AudioParameterChoice& prm; int current = 0; FlatButton prev { "<", FlatButton::Plain }, next { ">", FlatButton::Plain };
    juce::ParameterAttachment link;
};

// the logo, burned into the front panel around the Warmth knob. Its ring glows with Warmth, breathes with how loud you play
// and flares with every pluck. The arm of the G is cut out and becomes the pointer of the Warmth knob (GArm, drawn on top).
class LogoGlow : public juce::Component
{
public:
    LogoGlow();
    void paint (juce::Graphics&) override;
    void setGlow (float g) { if (std::abs (g - glow) > 0.008f) { glow = g; repaint(); } }
    juce::Image arm, armLit;                          // the G arm alone, same size as the ring pictures
    static constexpr float pivotX = 0.505f, pivotY = 0.522f;   // where the arm starts, in parts of the picture
private:
    juce::Image burnt, lit; float glow = 0.5f;
};

class GArm : public juce::Component
{
public:
    explicit GArm (const LogoGlow& l) : logo (l) { setInterceptsMouseClicks (false, false); }
    void paint (juce::Graphics&) override;
    void set (float knobAngle, float brightness) { if (std::abs (knobAngle - angle) > 0.002f || std::abs (brightness - bright) > 0.01f) { angle = knobAngle; bright = brightness; repaint(); } }
private:
    const LogoGlow& logo; float angle = 0.0f, bright = 0.5f;
};

// the Auto EQ curve: drag a point to move it, mouse wheel for width, right-click for more
class EqView : public juce::Component
{
public:
    explicit EqView (HollowProcessor& p) : proc (p) { setMouseCursor (juce::MouseCursor::CrosshairCursor); }
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override { grabbed = -1; }
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseExit (const juce::MouseEvent&) override { if (hover >= 0) { hover = -1; repaint(); } }
private:
    float xOf (float hz) const; float hzOf (float x) const; float yOf (float db) const; float dbOf (float y) const;
    juce::Point<float> pointOf (const gz::EqBand& b) const;
    int find (juce::Point<float> at) const;
    void menu (int band);
    HollowProcessor& proc; int grabbed = -1, hover = -1;
};

class HollowPanel : public juce::Component, private juce::Timer
{
public:
    static constexpr int W = 1080, H = 770;
    explicit HollowPanel (HollowProcessor&);
    ~HollowPanel() override;
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent& e) override { mouseMove (e); }
    void mouseExit (const juce::MouseEvent& e) override { mouseMove (e); }
private:
    void timerCallback() override;
    void showKnobs();
    void presetMenu();
    void savePreset();
    void goalMenu();
    Knob& add (int controlIndex, int diameter, float nameSize, int centreX, int top);
    void help (juce::Component& c, const juce::String& text) { c.getProperties().set ("help", text); }

    HollowProcessor& proc;
    HollowLook look;
    juce::Image wood;
    LogoGlow logo; GArm gArm { logo }; float smoothLevel = 0.0f;
    std::vector<std::unique_ptr<Knob>> knobs; std::vector<Knob*> byControl;
    FlatButton prev { "<", FlatButton::Plain }, next { ">", FlatButton::Plain }, presetName { "", FlatButton::Plain }, save { "Save", FlatButton::Plain }, compare { "Compare", FlatButton::Key }, live { "Live", FlatButton::Key };
    FlatButton analyze { "Analyze", FlatButton::Key }, goal { "", FlatButton::Key }, sparkleKinds[2] { { "Bright", FlatButton::Segment }, { "Natural", FlatButton::Segment } };
    EqView eq; std::unique_ptr<juce::FileChooser> chooser; int eqSeen = -1; float eqAmountSeen = -1.0f;
    FlatButton modes[3] { { "Off", FlatButton::Segment }, { "Pick", FlatButton::Segment }, { "Strum", FlatButton::Segment } };
    Chooser body, effect;
    std::unique_ptr<juce::ParameterAttachment> modeLink, compareLink, sparkleLink, liveLink;
    juce::String helpText; int modeShown = 0; float smoothPulse = 0.0f;
    static constexpr const char* idleHelp = "Point at a control to see what it does. Double-click a knob to reset it.";
};

class HollowEditor : public juce::AudioProcessorEditor
{
public:
    explicit HollowEditor (HollowProcessor&);
    void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xff553620)); }
    void resized() override;
private:
    HollowPanel panel;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HollowEditor)
};
