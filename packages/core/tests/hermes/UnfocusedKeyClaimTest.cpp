#include "FabricHost.h"
#include "OnJavaScriptThread.h"

#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

namespace react_native_linux {
namespace {

// `commit(tree)` mounts `[name, componentName, props, children]` nodes, tagged by name so a later commit updates them.
constexpr char kClaimFixture[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const nodes = {};
let nextTag = 10;
globalThis.events = [];
fabric.registerEventHandler((instance, type, payload) => {
  if (instance === null) {
    return;
  }
  if (type === 'topKeyDown') {
    globalThis.events.push(`down ${instance.name} ${payload.code}`);
  } else if (type === 'topKeyUp') {
    globalThis.events.push(`up ${instance.name} ${payload.code}`);
  } else if (type === 'topFocus') {
    globalThis.events.push(`focus ${instance.name}`);
  } else if (type === 'topChange') {
    globalThis.events.push(`change ${payload.text}`);
  }
});
const node = ([name, componentName, props, children = []]) => {
  if (nodes[name] === undefined) {
    nodes[name] = fabric.createNode((nextTag += 2), componentName, 1, { width: 100, height: 20, ...props }, { name });
  } else {
    nodes[name] = fabric.cloneNodeWithNewChildrenAndProps(nodes[name], props);
  }
  children.forEach((child) => fabric.appendChild(nodes[name], node(child)));
  return nodes[name];
};
globalThis.commit = (...tree) => {
  const children = fabric.createChildSet();
  tree.forEach((child) => fabric.appendChildToSet(children, node(child)));
  fabric.completeRoot(1, children);
};
globalThis.claims = { keyDownEvents: [{ code: 'KeyN', ctrlKey: true }, { code: 'KeyA', ctrlKey: true }, { code: 'Tab' },
  { code: 'Tab', ctrlKey: true }, { code: 'Tab', shiftKey: true }, { code: 'KeyM', altKey: true },
  { code: 'KeyM', metaKey: true }] };
globalThis.button = ['button', 'View', { accessible: true, isPressable: true }];
)JAVASCRIPT";

class UnfocusedKeyClaimTest : public ::testing::Test {
    ReactHost reactHost_;
    std::unique_ptr<FabricHost> fabricHost_ =
        std::make_unique<FabricHost>(reactHost_, facebook::react::Size{.width = 800, .height = 300});

protected:
    void SetUp() override { run(kClaimFixture); }

    void TearDown() override {
        fabricHost_->stopSurface();
        reactHost_.drainJavaScriptThread();
        fabricHost_.reset();

        EXPECT_FALSE(reactHost_.hasReportedFatalError());
    }

    void run(const std::string& script) {
        reactHost_.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "UnfocusedKeyClaimTest.js");
        reactHost_.drainJavaScriptThread();
        fabricHost_->dispatchInput({});
    }

    std::string send(const std::vector<InputEvent>& events) {
        return sendAndTakeEvents(reactHost_, *fabricHost_, events);
    }

    static InputEvent down(const std::string& key, const std::string& code, bool control = false) {
        return {.kind = InputEventKind::KeyPress, .key = key, .code = code, .modifiers = {.control = control}};
    }

    static InputEvent up(const std::string& key, const std::string& code, bool control = false) {
        return {.kind = InputEventKind::KeyRelease, .key = key, .code = code, .modifiers = {.control = control}};
    }

    std::string press(const std::string& key, const std::string& code, bool control = false) {
        return send({down(key, code, control), up(key, code, control)});
    }

    std::string pressWith(const std::string& key, const std::string& code, InputModifiers modifiers) {
        InputEvent pressed = down(key, code);
        InputEvent released = up(key, code);

        pressed.modifiers = modifiers;
        released.modifiers = modifiers;

        return send({pressed, released});
    }
};

TEST_F(UnfocusedKeyClaimTest, OnlyAClaimedKeyReachesTheViewAndItStopsThePlatformsAnswer) {
    run("commit(['screen', 'View', claims, [button]])");

    EXPECT_EQ(press("n", "KeyN", true), "down screen KeyN,up screen KeyN");
    EXPECT_EQ(press("n", "KeyN"), "");
}

TEST_F(UnfocusedKeyClaimTest, APlainKeyStaysThePlatformsSoTabStillStartsFocus) {
    run("commit(['screen', 'View', claims, [button]])");

    EXPECT_EQ(press("Tab", "Tab"), "focus button,up button Tab");
}

TEST_F(UnfocusedKeyClaimTest, AClaimedChordStartsNoFocusThoughThePlatformWouldAnswerIt) {
    run("commit(['screen', 'View', claims, [button]])");

    EXPECT_EQ(press("Tab", "Tab", true), "down screen Tab,up screen Tab");
}

TEST_F(UnfocusedKeyClaimTest, AnAltOrMetaKeyIsAChordToo) {
    run("commit(['screen', 'View', claims, [button]])");

    EXPECT_EQ(pressWith("m", "KeyM", {.alt = true}), "down screen KeyM,up screen KeyM");
    EXPECT_EQ(pressWith("m", "KeyM", {.meta = true}), "down screen KeyM,up screen KeyM");
}

TEST_F(UnfocusedKeyClaimTest, AShiftedKeyStaysThePlatformsToo) {
    run("commit(['screen', 'View', claims, [button]])");

    EXPECT_EQ(pressWith("Tab", "Tab", {.shift = true}), "focus button,up button Tab");
}

TEST_F(UnfocusedKeyClaimTest, ARepeatStaysWithTheViewThatGotThePress) {
    run("commit(['low', 'View', claims])");
    InputEvent repeat = down("n", "KeyN", true);
    repeat.repeat = true;

    EXPECT_EQ(send({down("n", "KeyN", true)}), "down low KeyN");

    run("commit(['low', 'View', claims], ['high', 'View', claims])");

    EXPECT_EQ(send({repeat, up("n", "KeyN", true)}), "down low KeyN,up low KeyN");
}

TEST_F(UnfocusedKeyClaimTest, ARepeatWithNoPressOfItsOwnReachesNoView) {
    run("commit(['screen', 'View', claims])");
    InputEvent repeat = down("n", "KeyN", true);
    repeat.repeat = true;

    EXPECT_EQ(send({repeat, up("n", "KeyN", true)}), "");
}

TEST_F(UnfocusedKeyClaimTest, AReleaseThatNeverCameDoesNotTakeTheNextOne) {
    run("commit(['screen', 'View', claims, [['field', 'TextInput', { accessible: true }]]])");

    EXPECT_EQ(send({down("n", "KeyN", true)}), "down screen KeyN");
    press("Tab", "Tab");

    EXPECT_EQ(press("n", "KeyN"), "down field KeyN,up field KeyN,change n");
}

TEST_F(UnfocusedKeyClaimTest, TheLastInSiblingZOrderWins) {
    run("commit(['below', 'View', claims], ['above', 'View', claims])");

    EXPECT_EQ(press("n", "KeyN", true), "down above KeyN,up above KeyN");

    run("commit(['below', 'View', { ...claims, zIndex: 1 }], ['above', 'View', claims])");

    EXPECT_EQ(press("n", "KeyN", true), "down below KeyN,up below KeyN");
}

TEST_F(UnfocusedKeyClaimTest, TheInnerOfTwoNestedViewsWins) {
    run("commit(['outer', 'View', claims, [['inner', 'View', claims]]])");

    EXPECT_EQ(press("n", "KeyN", true), "down inner KeyN,up inner KeyN");
}

TEST_F(UnfocusedKeyClaimTest, AViewOnACoveredScreenDoesNotGetTheKey) {
    run("commit(['shown', 'View', claims], ['covered', 'View', { display: 'none' }, [['hidden', 'View', claims]]])");

    EXPECT_EQ(press("n", "KeyN", true), "down shown KeyN,up shown KeyN");
}

TEST_F(UnfocusedKeyClaimTest, AnOpenModalKeepsTheKeyFromTheViewsBehindIt) {
    run("commit(['page', 'View', claims], ['modal', 'ModalHostView', { visible: true }, [['sheet', 'View', {}]]])");

    EXPECT_EQ(press("n", "KeyN", true), "");

    run("commit(['page', 'View', claims], ['modal', 'ModalHostView', { visible: true }, [['sheet', 'View', claims]]])");

    EXPECT_EQ(press("n", "KeyN", true), "down sheet KeyN,up sheet KeyN");
}

TEST_F(UnfocusedKeyClaimTest, TheReleaseGoesToTheViewThatGotThePressThoughFocusMovedSince) {
    run("commit(['screen', 'View', { keyDownEvents: [{ code: 'KeyN', ctrlKey: true }] }, [button]])");

    EXPECT_EQ(send({down("n", "KeyN", true)}), "down screen KeyN");
    EXPECT_EQ(press("Tab", "Tab"), "focus button,up button Tab");
    EXPECT_EQ(send({up("n", "KeyN", true)}), "up screen KeyN");
}

TEST_F(UnfocusedKeyClaimTest, AFocusedFieldSendsTheChordUpItsOwnPathAndKeepsItsEditorKeys) {
    run("commit(['screen', 'View', { keyDownEvents: [{ code: 'KeyN', ctrlKey: true }, { code: 'KeyA', ctrlKey: true }] "
        "},"
        "  [['field', 'TextInput', { accessible: true }]]])");
    press("Tab", "Tab");
    send({InputEvent{.kind = InputEventKind::KeyPress, .key = "a", .code = "KeyA", .text = "a"}});

    EXPECT_EQ(press("n", "KeyN", true), "down field KeyN,up field KeyN");

    press("a", "KeyA", true);

    EXPECT_EQ(send({InputEvent{.kind = InputEventKind::KeyPress, .key = "b", .code = "KeyB", .text = "b"}}),
              "down field KeyB,change b");
}

} // namespace
} // namespace react_native_linux
