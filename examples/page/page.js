// The page builds its document from script, the way a bundled web UI does.
function h(tag, className, children) {
  const element = document.createElement(tag);
  if (className) element.className = className;
  for (const child of [].concat(children || [])) {
    element.appendChild(typeof child === 'string' ? document.createTextNode(child) : child);
  }
  return element;
}

function card(name, value, note, fraction) {
  const fill = h('div', 'meter-fill');
  fill.style.width = `${Math.round(fraction * 100)}%`;
  return h('div', 'card', [
    h('div', 'card-name', name),
    h('div', 'card-value', value),
    h('div', 'card-note', note),
    h('div', 'meter', fill),
  ]);
}

const root = document.getElementById('root');
root.appendChild(h('div', 'header', [h('div', 'title', 'Galleria'), h('div', 'badge', 'example page')]));
root.appendChild(h('div', 'cards', [
  card('Style', '117', 'CSS properties, with the cascade, variables, transitions and keyframes.', 0.8),
  card('Layout', 'Flex', 'Rows, columns, wrapping, gaps, percentages and absolute boxes.', 0.65),
  card('Paint', '2', 'Kinds of primitive a renderer needs: fills and images.', 0.35),
]));
root.appendChild(h('div', 'footer', [
  h('div', 'hint', 'Rendered by galleria-render: script, style, layout and paint on the CPU, then a few dozen lines of rasterizer.'),
  h('div', 'button quiet', 'Back'),
  h('div', 'button', 'Continue'),
]));
