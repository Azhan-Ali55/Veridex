// Decorative classical facade drawn in SVG (no image files): pediment, entablature, fluted columns, steps.
// Used on both sides of the hero; the right-hand copy is mirrored with CSS.
const COLUMNS = [70, 170, 270, 370, 470];

export default function Columns() {
  return (
    <svg className="columns-art" viewBox="0 0 560 700" preserveAspectRatio="xMidYMax slice" aria-hidden="true" focusable="false">
      <defs>
        <linearGradient id="stone" x1="0" x2="1" y1="0" y2="0">
          <stop offset="0" stopColor="#8d8676" />
          <stop offset="0.45" stopColor="#5d584d" />
          <stop offset="1" stopColor="#2b2923" />
        </linearGradient>
        <linearGradient id="stoneTop" x1="0" x2="0" y1="0" y2="1">
          <stop offset="0" stopColor="#7a7466" />
          <stop offset="1" stopColor="#403d35" />
        </linearGradient>
        <linearGradient id="fade" x1="0" x2="0" y1="0" y2="1">
          <stop offset="0" stopColor="#101116" stopOpacity="0.55" />
          <stop offset="0.5" stopColor="#101116" stopOpacity="0" />
          <stop offset="1" stopColor="#101116" stopOpacity="0.65" />
        </linearGradient>
        <pattern id="flutes" width="9" height="10" patternUnits="userSpaceOnUse">
          <rect width="9" height="10" fill="url(#stone)" />
          <path d="M2 0v10M5.5 0v10" stroke="#1d1c18" strokeOpacity="0.45" strokeWidth="1.2" />
        </pattern>
      </defs>
      {/* pediment */}
      <polygon points="20,150 280,28 540,150" fill="url(#stoneTop)" />
      <polygon points="62,142 280,45 498,142" fill="#26241f" opacity="0.85" />
      <path d="M20 150h520" stroke="#a79e88" strokeOpacity="0.55" strokeWidth="2" />
      {/* entablature */}
      <rect x="30" y="150" width="500" height="22" fill="url(#stoneTop)" />
      <rect x="30" y="172" width="500" height="34" fill="#3b382f" />
      {Array.from({ length: 24 }, (_, i) => (
        <rect key={i} x={46 + i * 20.5} y="178" width="9" height="22" fill="#2a2822" opacity="0.8" />
      ))}
      <rect x="24" y="206" width="512" height="12" fill="url(#stoneTop)" />
      {/* columns */}
      {COLUMNS.map((x) => (
        <g key={x}>
          <rect x={x - 8} y="218" width="76" height="14" fill="url(#stoneTop)" />
          <path d={`M${x - 2} 232h64l-6 16h-52z`} fill="url(#stoneTop)" />
          <rect x={x + 2} y="248" width="56" height="360" fill="url(#flutes)" />
          <rect x={x + 2} y="248" width="56" height="360" fill="url(#fade)" />
          <rect x={x - 6} y="608" width="72" height="14" fill="url(#stoneTop)" />
          <rect x={x - 10} y="622" width="80" height="10" fill="#3b382f" />
        </g>
      ))}
      {/* steps */}
      <rect x="10" y="632" width="540" height="18" fill="url(#stoneTop)" />
      <rect x="-10" y="650" width="580" height="22" fill="#3b382f" />
      <rect x="-30" y="672" width="620" height="40" fill="#2d2b25" />
    </svg>
  );
}
