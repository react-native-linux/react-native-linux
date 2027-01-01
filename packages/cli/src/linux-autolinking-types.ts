interface NativeBuildDescriptor {
  readonly cmakeListsPath?: string | null;
  readonly componentDescriptors?: readonly string[];
  readonly cxxModuleCMakeListsModuleName?: string | null;
  readonly cxxModuleCMakeListsPath?: string | null;
  readonly cxxModuleHeaderName?: string | null;
  readonly sourceDir?: string | null;
}

interface AutolinkingDependency {
  readonly name: string;
  readonly platforms: {
    readonly android?: NativeBuildDescriptor | null;
    readonly linux?: NativeBuildDescriptor | null;
  };
  readonly root: string;
}

interface AutolinkingRequest {
  readonly applicationConfigPath: string;
  readonly dependencies: readonly AutolinkingDependency[];
  readonly listSourceFiles: (directoryPath: string) => readonly string[];
  readonly optedOutDependencyNames: ReadonlySet<string>;
  readonly readFile: (filePath: string) => string | null;
}

const isRecord = (value: unknown): value is Record<string, unknown> =>
  typeof value === "object" && value !== null && !Array.isArray(value);

interface NitroHybrid {
  readonly className: string;
  readonly header: string;
  readonly name: string;
}

interface LinkedLibrary {
  readonly cmakeListsPath: string;
  readonly moduleHeaderName: string | null;
  readonly moduleName: string | null;
}

const documentScanner = {
  kind: "linked",
  message: "react-native-document-scanner-plugin: linked the Linux DocumentScanner module",
  moduleHeaderName: "DocumentScanner",
  moduleName: null,
  packageName: "react-native-document-scanner-plugin",
  rule: "document-scanner",
} as const;

type CoreLibraryRule = "audio-api" | "nitro" | "op-sqlite" | "unistyles" | "webgpu";

const coreLibraryRules: ReadonlyMap<string, CoreLibraryRule> = new Map([
  ["@op-engineering/op-sqlite", "op-sqlite"],
  ["react-native-audio-api", "audio-api"],
  ["react-native-nitro-modules", "nitro"],
  ["react-native-unistyles", "unistyles"],
  ["react-native-webgpu", "webgpu"],
]);

type AutolinkingVerdict =
  | (Omit<typeof documentScanner, "message"> & VerdictMessage)
  | ({ readonly kind: "linked"; readonly rule: "cxx-fallback" | "explicit" } & LinkedLibrary & VerdictMessage)
  | ({
      readonly kind: "linked";
      readonly moduleHeaderName: null;
      readonly moduleName: null;
      readonly root: string;
      readonly rule: CoreLibraryRule;
    } & VerdictMessage)
  | ({
      readonly hybrids: readonly [NitroHybrid, ...NitroHybrid[]];
      readonly kind: "linked";
      readonly moduleHeaderName: null;
      readonly moduleName: null;
      readonly root: string;
      readonly rule: "nitro-hybrids";
    } & VerdictMessage)
  | ({ readonly kind: "expo-module" | "nitro" | "no-native-code" | "opted-out" | "rejected" } & VerdictMessage);

interface VerdictMessage {
  readonly message: string;
  readonly packageName: string;
}

type AutolinkedLibrary = Extract<AutolinkingVerdict, { readonly kind: "linked" }>;

/**
 * A dependency's codegen output: its `codegenConfig.name`, and the component descriptors the host registers —
 * those codegen generated, for every component spec that is not `interfaceOnly` (#149), and, when the library ships
 * its own component C++ in `common/cpp`, the ones its react-native.config.js lists as `componentDescriptors` that
 * a header there defines (#150). `sharedSourceDirectory` is that `common/cpp`, and `sharedDescriptorHeaders` the
 * headers in its `react/renderer/components/<name>` that define them.
 */
interface CodegenLibrary {
  readonly componentDescriptors: readonly string[];
  readonly name: string;
  readonly sharedDescriptorHeaders: readonly string[];
  readonly sharedSourceDirectory: string | null;
}

export type {
  AutolinkedLibrary,
  AutolinkingDependency,
  CodegenLibrary,
  AutolinkingRequest,
  AutolinkingVerdict,
  NativeBuildDescriptor,
  NitroHybrid,
};

export { coreLibraryRules, documentScanner, isRecord };
