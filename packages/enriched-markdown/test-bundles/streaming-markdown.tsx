// #639, #688: a long assistant reply streamed into EnrichedMarkdownText the way T3 Code streams one. Characters arrive
// by time, as from the network, and each frame renders whatever has arrived; the message is anchored to the bottom
// like a chat feed, so every new line moves and repaints the visible message. Like T3 Code, the parent passes fresh
// handlers, `renderers` and `markdownStyle` every render, and the reply carries a 150-line code fence plus a custom
// `demo` code block that finishes before the tail grows. The last section on screen when the stream ends is the
// golden: headings, a titled link, a table, a thematic break, a custom code block card, a resolved image, interactive
// GFM task items, an ordered list starting at 3, and hard and soft breaks.
import { AppRegistry, Text, View } from "react-native";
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
const earlyCustomBlock = `\`\`\`demo\nconst cached = true;\n\`\`\`\n\n`;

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

![Synthetic banner](https://rnl.local/banner.png)

- [x] Verified streaming slots
- [ ] Toggle task item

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

const StreamingMarkdown = (): React.JSX.Element => {
  const [length, setLength] = useState(0);
  const commits = useRef(0);
  const links = useRef(0);
  const height = useRef(0);
  const completedSlots = useRef(new Set<string>());
  const extraRendersAfterComplete = useRef(0);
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
        `streaming-markdown: rendered ${String(length)} characters, ${String(links.current)} links, ` +
          `${String(commits.current)} commits (at least ${String(minimumCommits)})`,
      );
      console.log(
        `streaming-markdown: custom code extra renders after complete = ${String(extraRendersAfterComplete.current)}`,
      );
      if (commits.current >= minimumCommits) {
        console.log("streaming-markdown: kept pace");
      }
      logHeight();
    }
  }, [length]);

  return (
    <View
      onLayout={() => console.log("streaming-markdown: committed")}
      style={{ backgroundColor: "#ffffff", flex: 1, overflow: "hidden" }}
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
        // and React Native clamps a taller paragraph (the 150-line fence) to it, where a chat's scroller would not.
        style={{ bottom: 16, left: 24, position: "absolute", right: 24 }}
      >
        <EnrichedMarkdownText
          flavor="github"
          markdown={message.slice(0, length)}
          markdownStyle={{
            code: { fontFamily: codeFont },
            codeBlock: { fontFamily: codeFont, marginBottom: 8 },
            h3: { marginBottom: 4 },
            h4: { marginBottom: 4 },
            h5: { marginBottom: 2 },
            h6: { marginBottom: 6 },
            image: { borderRadius: 6, height: 32, marginBottom: 8, marginTop: 2 },
            link: { color: "#2563EB", underline: true },
            list: { color: "#7C3AED", marginBottom: 8 },
            paragraph: { marginBottom: 8 },
            table: { marginBottom: 8 },
            taskList: {
              borderColor: "#6B7280",
              checkedColor: "#2563EB",
              checkedStrikethrough: true,
              checkedTextColor: "#6B7280",
              checkmarkColor: "#FFFFFF",
            },
            thematicBreak: { color: "#DC2626", height: 2, marginBottom: 8, marginTop: 6 },
          }}
          md4cFlags={{ hardSoftBreaks: true }}
          onImagePress={({ url }) => console.log(`streaming-markdown: pressed image ${url}`)}
          onLinkPress={({ url }) => console.log(`streaming-markdown: pressed ${url}`)}
          onLinksChange={(reported) => {
            links.current = reported.length;
          }}
          onTaskListItemPress={({ checked, index, text }) =>
            console.log(`streaming-markdown: task ${String(index)} checked=${String(checked)} text=${text}`)
          }
          renderers={{
            code: (block) => {
              if (block.language !== "demo") {
                return undefined;
              }
              if (completedSlots.current.has(block.id)) {
                extraRendersAfterComplete.current += 1;
              } else if (block.isComplete) {
                completedSlots.current.add(block.id);
              }
              return (
                <View
                  style={{
                    backgroundColor: "#0F172A",
                    borderColor: "#38BDF8",
                    borderRadius: 6,
                    borderWidth: 1,
                    padding: 8,
                  }}
                >
                  <Text style={{ color: "#38BDF8", fontFamily: codeFont, fontSize: 11, fontWeight: "bold" }}>
                    {`${block.language} · ${block.isComplete ? "complete" : "streaming"}`}
                  </Text>
                  <Text style={{ color: "#F8FAFC", fontFamily: codeFont, fontSize: 13 }}>{block.code}</Text>
                </View>
              );
            },
          }}
          resolveImageSource={async ({ url }) => {
            await Promise.resolve();
            if (url === "https://rnl.local/banner.png") {
              console.log(`streaming-markdown: resolved image ${url}`);
              return { uri: syntheticBannerUri };
            }
            return undefined;
          }}
        />
      </View>
    </View>
  );
};

AppRegistry.registerComponent("StreamingMarkdown", () => StreamingMarkdown);
AppRegistry.runApplication("StreamingMarkdown", { initialProps: {}, rootTag: 1 });
