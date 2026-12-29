import { useEffect, useState } from "react";
import { AppRegistry, StyleSheet, View, type RootTag } from "react-native";
import { Circle, Ellipse, G, Path, Polygon, Polyline, Rect, Svg } from "react-native-svg";
import { iconNames, LucideIcon } from "./svg-lucide.tsx";

const styles = StyleSheet.create({
  page: { backgroundColor: "#172236", flex: 1, padding: 20, gap: 20 },
  icons: { alignItems: "center", flexDirection: "row", gap: 12 },
  tile: { alignSelf: "flex-start", backgroundColor: "#243551", transform: [{ translateX: 24 }, { scaleX: 1.25 }] },
});

const SvgShapesApp = (): React.JSX.Element => {
  const [updated, setUpdated] = useState(false);

  useEffect(() => {
    console.log(updated ? "svg-shapes: nested shape updated and sibling removed" : "svg-shapes: ready");
  }, [updated]);

  return (
    <View style={styles.page}>
      <Svg width={280} height={100} viewBox="0 0 140 50" fill="#63d7bd">
        <Circle cx={11} cy={12} r={8} />
        <Ellipse cx={36} cy={12} rx={12} ry={7} fill="#f28482" fillOpacity={0.75} />
        <Rect x="51%" y={4} width={30} height={16} rx={5} ry={2} fill="#ffcc69" />
        <Path d="M112 6h25v15h-25zm5 4h15v7h-15z" fill="#edf4fa" fillRule="evenodd" />
        <Polyline points="2,44 13,30 24,44" fill="none" stroke="#edf4fa" strokeWidth={3} strokeLinejoin="bevel" />
        <Polygon points="36,44 48,27 60,44" stroke="#f28482" strokeWidth={2} strokeLinejoin="round" />
        <Path
          d="M74 43q18 -25 36 -7t28 -8"
          fill="none"
          stroke="#ffcc69"
          strokeWidth={3}
          strokeDasharray="4 3"
          strokeDashoffset={2}
          strokeLinecap="round"
          strokeOpacity={0.7}
        />
      </Svg>
      <View style={styles.icons}>
        {iconNames.map((name) => <LucideIcon key={name} name={name} size={32} color="#edf4fa" />)}
      </View>
      <View style={styles.tile}>
        <Svg
          width={144}
          height={88}
          viewBox="10 20 60 60"
          preserveAspectRatio="xMaxYMid meet"
          onStartShouldSetResponder={() => true}
          onResponderRelease={() => {
            console.log("svg-shapes: root pressed");
            setUpdated(true);
          }}
        >
          <G transform="translate(40 50)" opacity={0.8} fill="#63d7bd">
            <G transform={updated ? "rotate(25)" : "rotate(-25)"}>
              <Rect x={-14} y={-6} width={28} height={12} rx={4} fill={updated ? "#ffcc69" : "#63d7bd"} />
              {!updated && <Circle cx={0} cy={18} r={6} fill="#f28482" />}
            </G>
          </G>
        </Svg>
      </View>
    </View>
  );
};

AppRegistry.registerComponent("SvgShapes", () => SvgShapesApp);
const createRootTag: (rootTag: number) => RootTag = require("react-native/Libraries/ReactNative/RootTag").createRootTag;
AppRegistry.runApplication("SvgShapes", { initialProps: {}, rootTag: createRootTag(1) });
