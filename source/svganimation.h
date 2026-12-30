#ifndef LUNASVG_SVGANIMATION_H
#define LUNASVG_SVGANIMATION_H

#include "svgelement.h"

#include <memory>
#include <optional>
#include <set>

namespace lunasvg {

class PathMeasure;

// How the time runs from a value to the next one.
struct AnimationEasing {
    enum class Type : uint8_t { Linear, Hold, Steps, Cubic };

    static AnimationEasing parse(std::string_view input);
    float at(float time) const;

    Type type = Type::Linear;
    float values[4] = {}; // the points of the curve, or the number of steps and whether they jump at the start and at the end
};

// An <animate>, <set>, <animateTransform> or <animateMotion>, as it is written.
struct AnimationNode {
    std::string name;
    SVGElement* parent;
    std::map<std::string, std::string, std::less<>> attributes;
};

// A block of @keyframes.
struct KeyframeRule {
    std::vector<float> offsets;
    std::vector<std::pair<PropertyID, std::string>> declarations;
};

class SVGAnimations {
public:
    explicit SVGAnimations(SVGRootElement* rootElement);
    ~SVGAnimations();

    AnimationNode* addNode(std::string_view name, SVGElement* parent);
    void setKeyframes(const std::string& name, std::vector<KeyframeRule> rules);

    // The ones that the style of an element refers to.
    void addFromStyle(SVGElement* element, const SVGVariables& variables, bool isDark);
    void addFromNodes();
    void addClone(const SVGElement* element, SVGElement* clone);

    bool isEmpty() const { return m_slots.empty(); }

    // Gives every property its value at that second. Returns whether they change afterwards.
    bool setTime(double time);

    // Whether some of them wait for a click.
    bool isClickable() const;

    // Starts and stops the ones that wait for a click in a place, at the time the document is at.
    void click(const Point& point);
    void forgetClicks();

private:
    struct Keyframe {
        float offset;
        std::string value; // empty for the one that the element has without the animation
        AnimationEasing easing;
    };

    struct Trigger {
        double offset;
        int source; // the animation that it waits for, or -1
        bool isAfterEnd; // of the source, instead of its start
        const SVGElement* element = nullptr; // the one that has to be clicked
        bool isLeaving = false; // with the first click out of it
    };

    struct Animation {
        std::vector<Keyframe> frames;
        std::shared_ptr<PathMeasure> path; // the frames are then fractions of its length
        float rotation = 0.f;
        bool followsPath = false;

        double duration = 0.0; // of each repetition
        double activeDuration = 0.0;
        bool isStyle = false;
        bool isTransform = false;
        bool isAdditive = false;
        bool isCumulative = false;
        bool isReversed = false;
        bool isAlternate = false;
        bool isPaused = false;
        bool staysBefore = false;
        bool staysAfter = false;
        bool restarts = true;
        bool restartsWhileActive = true;

        std::vector<Trigger> begins;
        std::vector<Trigger> ends;
        std::vector<int> dependents;

        bool hasStarted = false;
        double begin = 0.0;
        double end = 0.0;
    };

    struct Target {
        SVGElement* element;
        std::optional<Attribute> base;
        std::optional<std::string> current;
    };

    // A property of an element and of its copies.
    struct Slot {
        PropertyID id;
        std::vector<Target> targets;
        std::vector<int> animations;
    };

    struct Event {
        double time;
        bool isBegin;
        int animation;
        bool operator<(const Event& event) const { return std::tie(time, isBegin, animation) < std::tie(event.time, event.isBegin, event.animation); }
    };

    void add(SVGElement* element, PropertyID id, Animation animation);
    std::vector<Trigger> parseTriggers(std::string_view input, const std::map<std::string, int, std::less<>>& ids, const SVGElement* element) const;
    void restart();
    void schedule(int source, bool isEnd, double time);
    void process(const Event& event);
    bool apply(const Animation& animation, const Target& target, PropertyID id, std::string& value) const;

    SVGRootElement* m_rootElement;
    std::vector<AnimationNode*> m_nodes;
    std::map<std::string, std::vector<KeyframeRule>, std::less<>> m_keyframes;
    std::vector<Animation> m_animations;
    std::vector<Slot> m_slots;
    std::map<std::pair<const SVGElement*, PropertyID>, size_t> m_slotOf;
    std::set<Event> m_events;
    std::vector<Event> m_clicks;
    const SVGElement* m_clicked = nullptr;
    double m_time = -1.0;
};

} // namespace lunasvg

#endif // LUNASVG_SVGANIMATION_H
