declare module "@react-native/codegen/lib/cli/combine/combine-js-to-schema.js" {
  import type { SchemaType } from "@react-native/codegen/lib/CodegenSchema.js";
  export const combineSchemasInFileList: (files: readonly string[], platform: string) => SchemaType;
}
