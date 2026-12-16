// For a standalone build run "node build.mjs" in this folder.
// The existing repository can also use its usual Vite build.
import { createHash } from 'node:crypto';
import { cpSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = dirname(fileURLToPath(import.meta.url));
const source = name => readFileSync(join(root, name), 'utf8');
const output = join(root, 'dist');
const assets = join(output, 'assets');
mkdirSync(assets, { recursive: true });
cpSync(join(root, 'public'), output, { recursive: true });
cpSync(join(root, 'fonts'), assets, { recursive: true });

function moduleFile(name, code) {
  // Keep line breaks and quoted text intact.
  code = code.split(/\r?\n/).map(line => line.trim())
    .filter(line => line && !line.startsWith('//')).join('\n') + '\n';
  const digest = createHash('sha256').update(code).digest('hex').slice(0, 12);
  const filename = name + '-' + digest + '.js';
  writeFileSync(join(assets, filename), code);
  return filename;
}

const paperFile = moduleFile('papers', source('papers.js'));
const entryFile = moduleFile('index', source('script.js').replace('./papers.js', './' + paperFile));
const css = source('style.css')
  .replace(/\/\*[\s\S]*?\*\//g, '')
  .replaceAll('./fonts/', './assets/')
  .replace(/\s+/g, ' ')
  .replace(/\s*([{};,])\s*/g, '$1')
  .replace(/: /g, ':').replace(/;}/g, '}').trim();
const html = source('index.html')
  .replace(/<!--[^]*?-->/g, '')
  .replaceAll('./fonts/', './assets/')
  .replace('./script.js', './assets/' + entryFile)
  .replace('<link rel="stylesheet" href="./style.css">', () => '<style>' + css + '</style>')
  .replace(/\n\s*/g, '\n');
writeFileSync(join(output, 'index.html'), html);
console.log('Built', output);
