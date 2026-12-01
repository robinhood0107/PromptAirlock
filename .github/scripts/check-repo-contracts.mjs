import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { posix, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

function markdownBody(value) {
  const lines = [];
  let fence;
  for (const line of value.split(/\r?\n/)) {
    const marker = line.match(/^ {0,3}(`{3,}|~{3,})/)?.[1];
    if (fence) {
      if (marker?.[0] === fence[0] && marker.length >= fence.length && line.trim() === marker) fence = undefined;
    } else if (marker) {
      fence = marker;
    } else {
      lines.push(line);
    }
  }
  return lines.join('\n').replace(/<!--[\s\S]*?-->/g, '');
}

function headingAnchors(value) {
  const anchors = new Set();
  for (const heading of markdownBody(value).matchAll(/^ {0,3}#{1,6}\s+(.*?)\s*#*$/gm)) {
    const stem = heading[1].trim().toLowerCase().replace(/<[^>]+>/g, '')
      .replace(/\[([^\]]+)\]\([^)]*\)/g, '$1').replace(/[^\p{L}\p{N}\p{M}_\-\s]/gu, '')
      .replace(/\s/g, '-');
    let anchor = stem;
    for (let suffix = 1; anchors.has(anchor); suffix++) anchor = stem + '-' + suffix;
    anchors.add(anchor);
  }
  for (const html of markdownBody(value).matchAll(/<a\b[^>]*(?:id|name)=["']([^"']+)["'][^>]*>/gi)) anchors.add(html[1]);
  return anchors;
}

export function inspectLinks(files, read) {
  const tracked = new Set(files);
  const cached = new Map();
  const problems = [];
  let examined = 0;
  for (const file of files.filter((name) => name.endsWith('.md'))) {
    const doc = markdownBody(read(file));
    const inline = /\[[^\]\n]*\]\(\s*(<[^>\n]+>|[^\s)]+)(?:\s+["'][^\n]*?["'])?\s*\)/g;
    const references = /^ {0,3}\[[^\]\n]+\]:\s*(<[^>\n]+>|\S+)/gm;
    for (const match of [...doc.matchAll(inline), ...doc.matchAll(references)]) {
      const address = match[1].replace(/^<|>$/g, '');
      if (/^(?:[a-z][a-z0-9+.-]*:|\/\/)/i.test(address)) continue;
      examined++;
      const [target, anchor] = address.split('#', 2);
      let resolved;
      try {
        resolved = target ? posix.normalize(posix.join(posix.dirname(file), decodeURIComponent(target))) : file;
        if (!tracked.has(resolved)) {
          const directory = resolved.replace(/\/$/, '') + '/';
          if (anchor || !files.some((name) => name.startsWith(directory))) throw new Error('missing_target');
        }
        if (anchor && resolved.endsWith('.md')) {
          if (!cached.has(resolved)) cached.set(resolved, headingAnchors(read(resolved)));
          if (!cached.get(resolved).has(decodeURIComponent(anchor))) throw new Error('missing_anchor');
        }
      } catch {
        problems.push(file + ' → ' + address);
      }
    }
  }
  return { examined, problems };
}

export function checkVersions(read) {
  const cmake = read('CMakeLists.txt');
  const version = cmake.match(/project\(prompt_airlock VERSION ([0-9]+\.[0-9]+\.[0-9]+)\s/)?.[1];
  const packageManifest = JSON.parse(read('vcpkg.json'));
  const cargo = read('vault/Cargo.toml').split('[workspace.package]')[1]?.split(/^\[/m)[0];
  const lock = read('vault/Cargo.lock').split('[[package]]')
    .find((entry) => /^name = "prompt-airlock-vault"$/m.test(entry));
  const rust = read('vault/rust-toolchain.toml').match(/^channel = "([^"]+)"$/m)?.[1];
  if (!version || packageManifest.version !== version ||
      cargo?.match(/^version = "([^"]+)"$/m)?.[1] !== version ||
      lock?.match(/^version = "([^"]+)"$/m)?.[1] !== version ||
      !/^\d+\.\d+\.\d+$/.test(rust ?? '') ||
      !/^[a-f0-9]{40}$/.test(packageManifest['builtin-baseline']) ||
      !/set\(CMAKE_CXX_STANDARD 23\)/.test(cmake) || !/set\(CMAKE_CXX_STANDARD_REQUIRED ON\)/.test(cmake)) {
    throw new Error('manifest_version_or_cpp_standard_mismatch');
  }
  return version;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const tracked = execFileSync('git', ['ls-files', '-z'], { encoding: 'utf8' }).split('\0').filter(Boolean);
  const read = (file) => readFileSync(file, 'utf8');
  try {
    console.log('version=' + checkVersions(read));
    const { examined, problems } = inspectLinks(tracked, read);
    console.log('relative_links=' + examined);
    if (problems.length) {
      for (const problem of problems) console.error(problem);
      process.exitCode = 1;
    }
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}
