/// What a theme is made of, for one appearance. Everything else is a mixture of these.
struct Shades: Sendable {
    /// Behind the panes, beside them, and of a pane.
    let window: RGB
    let side: RGB
    let pane: RGB
    let text: RGB
    let accent: RGB
    /// Of the terminal: black, red, green, yellow, blue, magenta, cyan, white, and the same in bright. On
    /// a light ground "white" is a gray, because programs write with it.
    let named: [RGB]
}

/// Colors that a person can choose instead of the ones of macOS.
struct Theme: Sendable {
    let name: String
    let dark: Shades
    let light: Shades

    /// Nothing for the look of macOS, and for a name that nobody knows.
    static func named(_ name: String) -> Theme? { all.first { $0.name == name } }

    func shades(isDark: Bool) -> Shades { isDark ? dark : light }

    static let all: [Theme] = [
        Theme(
            name: "Native",
            dark: Shades(
                window: 0x161819, side: 0x1c1f20, pane: 0x232728, text: 0xe9eceb, accent: 0x0a84ff,
                named: [
                    0x2b3032, 0xff6961, 0x5fcf8f, 0xf0c04a, 0x5aa9ff, 0xc792ea, 0x56c8d8, 0xcdd3d1,
                    0x7a8482, 0xff8a83, 0x85dfab, 0xf7d57e, 0x8cc4ff, 0xdab4f2, 0x86dbe7, 0xf4f7f6,
                ]),
            light: Shades(
                window: 0xe4e7e6, side: 0xf0f2f1, pane: 0xfbfcfb, text: 0x1c2220, accent: 0x0a6fe0,
                named: [
                    0x1c2220, 0xc62f2b, 0x1c7f4f, 0x946200, 0x0a62c8, 0x8a3fb8, 0x0b7a8a, 0x66706d,
                    0x5a6562, 0xd64540, 0x24935d, 0xa87200, 0x1f78e0, 0x9f55cc, 0x148c9e, 0x808a87,
                ])),
        Theme(
            name: "GitHub",
            dark: Shades(
                window: 0x010409, side: 0x0d1117, pane: 0x151b23, text: 0xe6edf3, accent: 0x2f81f7,
                named: [
                    0x484f58, 0xff7b72, 0x3fb950, 0xd29922, 0x58a6ff, 0xbc8cff, 0x39c5cf, 0xb1bac4,
                    0x6e7681, 0xffa198, 0x56d364, 0xe3b341, 0x79c0ff, 0xd2a8ff, 0x56d4dd, 0xffffff,
                ]),
            light: Shades(
                window: 0xe6eaef, side: 0xf6f8fa, pane: 0xffffff, text: 0x1f2328, accent: 0x0969da,
                named: [
                    0x24292f, 0xcf222e, 0x116329, 0x4d2d00, 0x0969da, 0x8250df, 0x1b7c83, 0x6e7781,
                    0x57606a, 0xa40e26, 0x1a7f37, 0x633c01, 0x218bff, 0xa475f9, 0x3192aa, 0x8c959f,
                ])),
        Theme(
            name: "Catppuccin",
            dark: Shades(
                window: 0x11111b, side: 0x181825, pane: 0x1e1e2e, text: 0xcdd6f4, accent: 0xcba6f7,
                named: [
                    0x45475a, 0xf38ba8, 0xa6e3a1, 0xf9e2af, 0x89b4fa, 0xf5c2e7, 0x94e2d5, 0xbac2de,
                    0x585b70, 0xf38ba8, 0xa6e3a1, 0xf9e2af, 0x89b4fa, 0xf5c2e7, 0x94e2d5, 0xa6adc8,
                ]),
            light: Shades(
                window: 0xdce0e8, side: 0xe6e9ef, pane: 0xeff1f5, text: 0x4c4f69, accent: 0x8839ef,
                named: [
                    0x5c5f77, 0xd20f39, 0x40a02b, 0xdf8e1d, 0x1e66f5, 0xea76cb, 0x179299, 0x7c7f93,
                    0x6c6f85, 0xd20f39, 0x40a02b, 0xdf8e1d, 0x1e66f5, 0xea76cb, 0x179299, 0x8c8fa1,
                ])),
        Theme(
            name: "Dracula",
            dark: Shades(
                window: 0x191a21, side: 0x21222c, pane: 0x282a36, text: 0xf8f8f2, accent: 0xbd93f9,
                named: [
                    0x21222c, 0xff5555, 0x50fa7b, 0xf1fa8c, 0xbd93f9, 0xff79c6, 0x8be9fd, 0xf8f8f2,
                    0x6272a4, 0xff6e6e, 0x69ff94, 0xffffa5, 0xd6acff, 0xff92df, 0xa4ffff, 0xffffff,
                ]),
            light: Shades(
                window: 0xe2e2ec, side: 0xeeeef5, pane: 0xf8f8fc, text: 0x282a36, accent: 0x7c4bd6,
                named: [
                    0x282a36, 0xcb3a2a, 0x14710a, 0x846e15, 0x644ac9, 0xa3144d, 0x036a96, 0x6c6e80,
                    0x635d97, 0xd74c3d, 0x198d0c, 0x9e841a, 0x7862d0, 0xbf185a, 0x047fb4, 0x8a8ca0,
                ])),
        Theme(
            name: "Nord",
            dark: Shades(
                window: 0x242933, side: 0x2e3440, pane: 0x343b48, text: 0xe5e9f0, accent: 0x88c0d0,
                named: [
                    0x3b4252, 0xbf616a, 0xa3be8c, 0xebcb8b, 0x81a1c1, 0xb48ead, 0x88c0d0, 0xe5e9f0,
                    0x616e88, 0xd0737c, 0xb4cd9f, 0xf0d6a2, 0x97b4d1, 0xc5a3bf, 0x8fbcbb, 0xeceff4,
                ]),
            light: Shades(
                window: 0xd8dee9, side: 0xe5e9f0, pane: 0xf2f4f8, text: 0x2e3440, accent: 0x3d7a96,
                named: [
                    0x2e3440, 0xa9434d, 0x4f7638, 0x8a6414, 0x3f6b99, 0x865682, 0x2f7183, 0x68748c,
                    0x5a657b, 0xbf616a, 0x5f8a46, 0xa0761d, 0x5e81ac, 0x9b6a96, 0x3d8599, 0x7f8aa1,
                ])),
        Theme(
            name: "Solarized",
            dark: Shades(
                window: 0x001f27, side: 0x002b36, pane: 0x073642, text: 0xdfe6dc, accent: 0x268bd2,
                named: [
                    0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0xeee8d5,
                    0x586e75, 0xe8605d, 0x9fb31a, 0xcfa21f, 0x55a6e0, 0xe0629f, 0x52bdb5, 0xfdf6e3,
                ]),
            light: Shades(
                window: 0xe4ddc8, side: 0xeee8d5, pane: 0xfdf6e3, text: 0x3f545b, accent: 0x1f78b8,
                named: [
                    0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0x7b8c8f,
                    0x586e75, 0xcb4b16, 0x728400, 0x9c7600, 0x1f78b8, 0x6c71c4, 0x208a82, 0x93a1a1,
                ])),
        Theme(
            name: "Material",
            dark: Shades(
                window: 0x101114, side: 0x18191d, pane: 0x202126, text: 0xe6e6ea, accent: 0xbb86fc,
                named: [
                    0x3a3b42, 0xf28b82, 0x81c995, 0xfdd663, 0x8ab4f8, 0xd7aefb, 0x78d9ec, 0xd5d5da,
                    0x7f8089, 0xf6aea9, 0xa8dab5, 0xfde293, 0xaecbfa, 0xe4c6fc, 0xa1e4f2, 0xffffff,
                ]),
            light: Shades(
                window: 0xe5e4ea, side: 0xf1f0f6, pane: 0xfdfcff, text: 0x1d1b20, accent: 0x6750a4,
                named: [
                    0x1d1b20, 0xb3261e, 0x146c2e, 0x7a5900, 0x0b57d0, 0x7d3cbd, 0x006a77, 0x6b6872,
                    0x5d5a64, 0xc5372f, 0x1f8540, 0x936c00, 0x2f6fe0, 0x9254d0, 0x0e8293, 0x85828d,
                ])),
        Theme(
            name: "One Dark Pro",
            dark: Shades(
                window: 0x1e2228, side: 0x21252b, pane: 0x282c34, text: 0xd7dae0, accent: 0x61afef,
                named: [
                    0x3f4451, 0xe06c75, 0x98c379, 0xe5c07b, 0x61afef, 0xc678dd, 0x56b6c2, 0xd7dae0,
                    0x6b7280, 0xf08a92, 0xb0d696, 0xefd19a, 0x86c3f4, 0xd798e8, 0x7bcad4, 0xffffff,
                ]),
            light: Shades(
                window: 0xe2e3e6, side: 0xeeeff1, pane: 0xfafafa, text: 0x383a42, accent: 0x3b6fe0,
                named: [
                    0x383a42, 0xe45649, 0x50a14f, 0xc18401, 0x4078f2, 0xa626a4, 0x0184bc, 0x7a7c84,
                    0x696c77, 0xca3f33, 0x3f8a3e, 0xa06d00, 0x2f62d0, 0x8b1f89, 0x016d9c, 0x8e9097,
                ])),
        Theme(
            name: "Tokyo Night",
            dark: Shades(
                window: 0x11121a, side: 0x16161e, pane: 0x1a1b26, text: 0xc8d0f0, accent: 0x7aa2f7,
                named: [
                    0x32344a, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xa9b1d6,
                    0x565f89, 0xff8ea2, 0xb6df8a, 0xecc48b, 0x99b8f9, 0xcdb4f9, 0xa2dcff, 0xc0caf5,
                ]),
            light: Shades(
                window: 0xcdcfd9, side: 0xd8dae4, pane: 0xe6e7ed, text: 0x343b58, accent: 0x2e5fc9,
                named: [
                    0x343b58, 0x8c4351, 0x385f0d, 0x8f5e15, 0x34548a, 0x5a4a78, 0x0f4b6e, 0x6a6f85,
                    0x565a6e, 0xa3485a, 0x4a7a14, 0xa16e1f, 0x2e5fc9, 0x7a5fae, 0x166f9f, 0x80859a,
                ])),
    ]
}
