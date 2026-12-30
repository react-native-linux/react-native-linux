# @react-native-linux/enriched-markdown

The Linux `EnrichedMarkdownText` of https://github.com/software-mansion-labs/react-native-enriched-markdown, the
streaming markdown view T3 Code renders every message with. A `linux` bundle resolves `react-native-enriched-markdown`
to this package when it is installed (`packages/cli/src/package-aliases.ts`).

## Why this package reimplements the component

The upstream library ships a native component (md4c parsing into Objective-C and Kotlin text views) and,
for the web, md4c compiled to WebAssembly rendering into the DOM. Hermes has no WebAssembly and Linux has no DOM, so
neither runs here (#639 has the measurements).

This package is therefore its own, small implementation of the library's props: markdown-it parses, and the
markdown is drawn as React Native `Text` and `View`, so it lays out and paints through the platform's paragraph
pipeline like any other text.

- `src/lex.ts`: lexes a streamed reply by its tail across `commonmark` and `github` flavors, including GFM task indices. Blocks before the last
  two keep their objects, so their memoised renders are skipped and an append costs only the blocks it touches.
- `src/slots.ts`: code/image block slot extraction and `resolveImageSource` request lifecycle.
- `src/styles.ts`: the library's default style for each element, with `markdownStyle` laid over it.
- `src/blocks.tsx`, `src/image-view.tsx`, `src/task-item.tsx`, `src/index.tsx`: the component tree.

## Parity

| Prop or slot | Linux | Notes |
| --- | --- | --- |
| `markdown` | yes | Lexed by its tail while it streams. |
| `flavor` | yes | Defaults to `"commonmark"` (tables, strikethrough, autolinks, task lists, block slots and `resolveImageSource` off); pass `"github"` for GFM, where bare `www.` addresses are not linked. |
| `markdownStyle` | partly | Headings, paragraph, emphasis, strong, strikethrough, inline code, code block, link, list, blockquote, table, thematic break, `image`, `inlineImage` and `taskList`. `image` `aspectRatio`, `maxHeight`, `resizeMode` and other unlisted fields are ignored. |
| `containerStyle` | yes | |
| `selectable` | yes | Per paragraph. |
| `onLinkPress` | partly | A linked image presses; link text does not yet, because Linux does not deliver a press to a nested `<Text>` ([#984](https://github.com/react-native-linux/react-native-linux/issues/984)). Read when pressed, so a new function each render costs nothing. |
| `onLinksChange` | yes | Active in `flavor="github"`; reported after a commit, only when the links differ. |
| `md4cFlags.hardSoftBreaks` | yes | |
| other `md4cFlags` | no | `latexMath`, `admonitions`, `preserveWindowsPaths` and the rest are ignored. |
| `renderers` (`code`, `image`) | yes | Active in `flavor="github"` with streaming `isComplete` from markdown-it's open tail (an unclosed fence at the end of a finished reply keeps `isComplete: false`); `video` and `link` slots are not implemented. Keep the functions stable (`useMemo` or React Compiler): a new one renders every block again. |
| images, `resolveImageSource`, `onImagePress` | yes | Block and inline images through the platform `Image` (URLs kept as written; `file:` images and links parse as in the library, and the app decides what a press does); `resolveImageSource` runs in `flavor="github"`, drops stale answers and re-runs if a leading image becomes inline when text follows it. A new resolver function is asked about every image again (the library asks each once), so keep it stable. |
| task lists, `onTaskListItemPress`, `enableTaskListItemToggle` | yes | Active in `flavor="github"` with accessible checkbox semantics (`checkbox` role, `checked`/`disabled` state, keyboard Space toggle). |
| `onLinkLongPress`, link context menus, link variants and pills | no | |
| LaTeX, admonitions, spoilers | no | |

Code uses the `monospace` generic, which fontconfig resolves.
