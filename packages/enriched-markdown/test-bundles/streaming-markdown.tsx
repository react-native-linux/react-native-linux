// #639, #688: a long assistant reply streamed into EnrichedMarkdownText the way T3 Code streams one. Characters arrive
// by time, as from the network, and each frame renders whatever has arrived; the message is anchored to the bottom
// like a chat feed, so every new line moves and repaints the visible message. Like T3 Code, the parent passes fresh
// handlers, `renderers` and `markdownStyle` every render, and the reply carries a 150-line code fence plus a custom
// `demo` code block that finishes before the tail grows. The last section on screen when the stream ends is the
// golden: headings, a titled link, a table, a thematic break, a custom code block card, a custom and a resolved image,
// interactive GFM task items with a nested list, inline and linked images, an ordered list starting at 3, and hard and
// soft breaks. A button then switches the theme and the renderers after mount and back again, as an appearance change does.
import { AppRegistry, Pressable, Text, View } from "react-native";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { EnrichedMarkdownText } from "react-native-enriched-markdown";

const section = (index: number): string => `## Step ${String(index)}: the *streamed* reply

Markdown arrives **a few characters at a time**, with \`inline code\`, ~~struck text~~ and a [link to the docs](https://reactnative.dev).

- A bullet with **bold** and _emphasis_
- A bullet with \`useState\` and a [second link](https://example.com)
  1. A nested ordered item
  2. Another nested item

> A quote the reply cites.

\`\`\`ts
const answer = await stream(\`step ${String(index)}\`);
\`\`\`

`;

const fenceLines = 150;
const fence = `\`\`\`ts\n${Array.from({ length: fenceLines }, (_, line) => `const line${String(line)} = step(${String(line)});`).join("\n")}\n\`\`\`\n\n`;
// Long enough to stay open for several frames, so the renderer is asked about it before and after it closes.
const earlyCustomBlock = `\`\`\`demo\n${"const cached = true;\n".repeat(20)}\`\`\`\n\n`;

const syntheticBannerUri =
  "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAKAAAAAgCAYAAACVf3P1AAABBElEQVR4Ae3BQVHAQBREwTe/cscBQjhhBlWIwAFHHOAAAygYwtZmkyj4FDXdenx+MxFNiohGG9P3yxOYRRjMIC4M4iSbK7Ezg5jMIMxiECexM4swmEFcGMRJNldiZwYxmUGYg8yNzCLMYAYxGcSdbK7EzgxiMoMwB5kbmUWYwQxiMog72RzEzixiMgizGMRJ7MwizGAGMRnEnWwOYmcWMRmEWQxf75/8KiIaFRGNiohGRUSjIqJREdGoiGhURDQqIhoVEY2KiEZFRKMiolER0aiIaFRENCoiGhURjYqIRkVEoyKiURHRqIhoVEQ0KiIaFRGNiohGG9PD6wf/nTmZ+AuKiEY/Xio7vtgo8IcAAAAASUVORK5CYII=";

const finale = `### Wrap-up

#### The [docs](https://reactnative.dev "Docs") cover the rest
##### A fifth-level heading
###### A sixth-level heading

| Element | Drawn |
| --- | --- |
| \`table\` | **yes** |

---

\`\`\`demo
const slots = "ready";
\`\`\`

![Synthetic chart](https://rnl.local/chart.png)

![Synthetic banner](https://rnl.local/banner.png)

- [x] Verified streaming slots
  - A plain nested note
- [ ] Toggle task item

Inline ![badge](https://rnl.local/badge.png), linked [![badge](https://rnl.local/linked.png)](https://rnl.local/linked) and bold **![one](https://rnl.local/bold.png)** **![two](https://rnl.local/bold.png)** badges.

3. Third, the list starts at three

4. Fourth, with a hard break\\
   and its second line

A soft break
on its own line.
`;

const sectionCount = 4;
const sections = Array.from({ length: sectionCount }, (_, index) => section(index + 1));
const message = `# A long streamed message\n\n${sections.slice(0, 2).join("")}${fence}${earlyCustomBlock}${sections.slice(2).join("")}${finale}`;
// A fast model's pace, about 250 tokens a second.
const charactersPerSecond = 1000;
const outputRefreshHz = 120;
// The reply must commit on at least half of the frames its stream spans, so a slow JS thread cannot pass the frame
// gate by committing less often.
const minimumCommits = Math.floor(((message.length / charactersPerSecond) * outputRefreshHz) / 2);
// The golden must not depend on a host's `monospace` alias, so code is drawn in the vendored Noto Sans.
const codeFont = "Noto Sans";

const syntheticBadgeUri =
  "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABQAAAAUCAYAAACNiR0NAAAAT0lEQVR42mNgoBf4Oo/7Pz5MNYNIMphUw/AaSq5hOA2lqoH4FIot9kLBRBlKrGGEDMVrIC7D8Bk6aiCNI4WiZDP4cwpNCgeaFF80KWApBQD+OrHnqOxPeQAAAABJRU5ErkJggg==";
const syntheticImageUris: Readonly<Record<string, string>> = {
  "https://rnl.local/badge.png": syntheticBadgeUri,
  "https://rnl.local/banner.png": syntheticBannerUri,
  "https://rnl.local/bold.png": syntheticBadgeUri,
  "https://rnl.local/linked.png": syntheticBadgeUri,
};

const logged = new Set<string>();
const logOnce = (line: string): void => {
  if (!logged.has(line)) {
    logged.add(line);
    console.log(`streaming-markdown: ${line}`);
  }
};
const completedSlots = new Set<string>();
let extraRendersAfterComplete = 0;

const resolveImageSource = async ({
  id,
  url,
}: {
  readonly id: string;
  readonly url: string;
}): Promise<{ readonly uri: string } | undefined> => {
  await Promise.resolve();
  const uri = syntheticImageUris[url];
  logOnce(`resolved image ${url} id ${id}`);
  return uri === undefined ? undefined : { uri };
};

type Theme = "dark" | "light";

const themes = {
  dark: {
    background: "#0B0F19",
    border: "#374151",
    card: "#312E81",
    cardAccent: "#FBBF24",
    heading: "#F9FAFB",
    link: "#93C5FD",
    list: "#C4B5FD",
    muted: "#9CA3AF",
    surface: "#111827",
    text: "#E5E7EB",
  },
  light: {
    background: "#ffffff",
    border: "#E5E7EB",
    card: "#0F172A",
    cardAccent: "#38BDF8",
    heading: "#111827",
    link: "#2563EB",
    list: "#7C3AED",
    muted: "#4B5563",
    surface: "#F9FAFB",
    text: "#1F2937",
  },
} as const;

// Built once per theme, as React Compiler keeps T3 Code's renderers until the appearance changes.
const createRenderers = (theme: Theme): React.ComponentProps<typeof EnrichedMarkdownText>["renderers"] => {
  const palette = themes[theme];
  const card = {
    backgroundColor: palette.card,
    borderColor: palette.cardAccent,
    borderRadius: 6,
    borderWidth: 1,
    padding: 8,
  };
  const title = { color: palette.cardAccent, fontFamily: codeFont, fontSize: 11, fontWeight: "bold" } as const;
  return {
    code: (block) => {
      if (block.language !== "demo") {
        return undefined;
      }
      logOnce(`${theme} code card ${block.isComplete ? "complete" : "streaming"}`);
      if (theme === "light" && completedSlots.has(block.id)) {
        extraRendersAfterComplete += 1;
      } else if (block.isComplete) {
        completedSlots.add(block.id);
      }
      return (
        <View style={card}>
          <Text style={title}>{`${block.language} · ${block.isComplete ? "complete" : "streaming"}`}</Text>
          <Text style={{ color: "#F8FAFC", fontFamily: codeFont, fontSize: 13 }}>{block.code}</Text>
        </View>
      );
    },
    image: (block) => {
      if (block.url !== "https://rnl.local/chart.png") {
        return undefined;
      }
      logOnce(`${theme} image card ${block.placement}`);
      return (
        <View style={card}>
          <Text style={title}>{`image renderer · ${block.altText}`}</Text>
        </View>
      );
    },
  };
};

const createMarkdownStyle = (theme: Theme): React.ComponentProps<typeof EnrichedMarkdownText>["markdownStyle"] => {
  const palette = themes[theme];
  const heading = { color: palette.heading };
  return {
    blockquote: { backgroundColor: palette.surface, borderColor: palette.border, color: palette.muted },
    code: { backgroundColor: palette.surface, fontFamily: codeFont },
    codeBlock: { fontFamily: codeFont, marginBottom: 8 },
    h1: heading,
    h2: heading,
    h3: { ...heading, marginBottom: 4 },
    h4: { ...heading, marginBottom: 4 },
    h5: { ...heading, marginBottom: 2 },
    h6: { ...heading, marginBottom: 6 },
    image: { borderRadius: 6, height: 32, marginBottom: 8, marginTop: 2 },
    link: { color: palette.link, underline: true },
    list: { color: palette.list, marginBottom: 8 },
    paragraph: { color: palette.text, marginBottom: 8 },
    table: { borderColor: palette.border, color: palette.text, marginBottom: 8 },
    taskList: {
      borderColor: "#6B7280",
      checkedColor: "#2563EB",
      checkedStrikethrough: true,
      checkedTextColor: "#6B7280",
      checkmarkColor: "#FFFFFF",
    },
    thematicBreak: { color: "#DC2626", height: 2, marginBottom: 8, marginTop: 6 },
  };
};

const renderers = { dark: createRenderers("dark"), light: createRenderers("light") };
const markdownStyles = { dark: createMarkdownStyle("dark"), light: createMarkdownStyle("light") };

const StreamingMarkdown = (): React.JSX.Element => {
  const [length, setLength] = useState(0);
  const [theme, setTheme] = useState<Theme>("light");
  // Set after the last commit of the stream, so `onLinksChange` arrives after mount with the Markdown unchanged.
  const [settled, setSettled] = useState(false);
  const commits = useRef(0);
  const taps = useRef(0);
  const height = useRef(0);
  const logHeight = (): void => console.log(`streaming-markdown: laid out ${String(Math.round(height.current))} px tall`);

  useEffect(() => {
    const startedAt = performance.now();
    let frame = 0;
    const arrive = (now: number): void => {
      const arrived = Math.min(message.length, Math.ceil(((now - startedAt) * charactersPerSecond) / 1000));

      setLength(arrived);
      if (arrived < message.length) {
        frame = requestAnimationFrame(arrive);
      }
    };

    frame = requestAnimationFrame(arrive);
    return () => cancelAnimationFrame(frame);
  }, []);

  // Logged once the whole reply is committed, not once it has arrived: a stream the renderer cannot keep up with
  // never gets here inside the scenario's frames.
  useLayoutEffect(() => {
    commits.current += 1;
    if (length === message.length) {
      console.log(
        `streaming-markdown: rendered ${String(length)} characters, ` +
          `${String(commits.current)} commits (at least ${String(minimumCommits)})`,
      );
      console.log(`streaming-markdown: custom code extra renders after complete = ${String(extraRendersAfterComplete)}`);
      if (commits.current >= minimumCommits) {
        console.log("streaming-markdown: kept pace");
      }
      logHeight();
      setSettled(true);
    }
  }, [length]);

  const streamed = message.slice(0, length);

  return (
    <View
      onLayout={() => console.log("streaming-markdown: committed")}
      style={{ backgroundColor: themes[theme].background, flex: 1, overflow: "hidden" }}
    >
      <View
        // The last append may not move the layout, and its layout event may arrive after the commit's effect, so both
        // log the height and the scenario expects the final one.
        onLayout={({ nativeEvent }) => {
          height.current = nativeEvent.layout.height;
          if (length === message.length) {
            logHeight();
          }
        }}
        // Positioned rather than flex-anchored: a flex child of a fixed-height column is measured against that height,
        // and React Native clamps a taller paragraph (the 150-line fence) to it, where a chat's scroller would not. The
        // bottom inset puts the top edge of the picture between two blocks, so the golden shows no cut shape.
        style={{ bottom: 68, left: 24, position: "absolute", right: 24 }}
      >
        <EnrichedMarkdownText
          flavor="github"
          // The dark pass also writes the open task back as checked, so an old tap must not return after it.
          markdown={theme === "dark" ? streamed.replace("- [ ] Toggle", "- [x] Toggle") : streamed}
          enableTaskListItemToggle={theme === "light"}
          markdownStyle={markdownStyles[theme]}
          md4cFlags={{ hardSoftBreaks: true }}
          onImagePress={({ url }) => console.log(`streaming-markdown: pressed image ${url}`)}
          onLinkPress={({ url }) => console.log(`streaming-markdown: pressed ${url}`)}
          {...(settled && {
            onLinksChange: (reported: readonly unknown[]) =>
              logOnce(`reported ${String(reported.length)} links after mount`),
          })}
          onTaskListItemPress={({ checked, index, text }) => {
            taps.current += 1;
            console.log(
              `streaming-markdown: task ${String(index)} checked=${String(checked)} text=${text} theme=${theme} tap=${String(taps.current)}`,
            );
          }}
          renderers={renderers[theme]}
          resolveImageSource={resolveImageSource}
        />
      </View>
      <Pressable
        onPress={() => setTheme(theme === "light" ? "dark" : "light")}
        style={{ bottom: 16, position: "absolute", right: 24 }}
      >
        <Text style={{ color: themes[theme].link, fontSize: 16 }}>Switch theme</Text>
      </Pressable>
    </View>
  );
};

AppRegistry.registerComponent("StreamingMarkdown", () => StreamingMarkdown);
AppRegistry.runApplication("StreamingMarkdown", { initialProps: {}, rootTag: 1 });
