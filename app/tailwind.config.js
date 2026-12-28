// PeerShare app theme: a near-black canvas, graphite panels and an electric-blue focus, in render pixels
// (baseWidth 1920 = the render width), so raw style numbers and classes share one scale.
export default {
  baseWidth: 1920,
  theme: {
    extend: {
      colors: {
        canvas: '#05070d',
        band: '#090d16',
        surface: {DEFAULT: '#0f1520', 2: '#151d2b', 3: '#1d2738'},
        line: '#243047',
        fg: '#f3f6fb',
        muted: '#a6b1c4',
        subtle: '#75839a',
        accent: {DEFAULT: '#3a86ff', hi: '#4cc9f0', deep: '#16306b'},
        good: '#4ade80',
        warn: '#fbbf24',
        bad: '#f87171',
      },
      fontFamily: {exo: './assets/Exo2.ttf'},
      fontSize: {
        xs: ['18px', '26px'], sm: ['21px', '30px'], base: ['24px', '34px'], lg: ['28px', '38px'],
        xl: ['34px', '44px'], '2xl': ['44px', '54px'], '3xl': ['56px', '66px'],
      },
    },
  },
};
