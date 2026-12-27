// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

// Regenerates ublock_resources.json from a checkout of
// https://github.com/brave/uBlock:
//
//   node generate_ublock_resources.mjs <path to the uBlock checkout>
//
// This does what brave-core-crx-packager does to build the resources
// component. See README.md.

import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'

const root = path.resolve(process.argv[2])
const load = (file) => import(pathToFileURL(path.join(root, file)).href)

const { default: redirects } = await load('src/js/redirect-resources.js')
const { builtinScriptlets } = await load('src/js/resources/scriptlets.js')

const MIME_TYPES = {
  css: 'text/css',
  gif: 'image/gif',
  html: 'text/html',
  js: 'application/javascript',
  json: 'application/json',
  mp3: 'audio/mp3',
  mp4: 'video/mp4',
  png: 'image/png',
  txt: 'text/plain',
  xml: 'text/xml',
}
const TEXT_EXTENSIONS = ['html', 'js', 'txt']

const resources = []
for (const [name, props] of redirects) {
  // The filter engine has no support for parameters.
  if (props.params || name === 'google-ima-dai.js') {
    continue
  }
  const extension = path.extname(name).slice(1)
  let content = fs.readFileSync(
    path.join(root, 'src/web_accessible_resources', name),
  )
  if (TEXT_EXTENSIONS.includes(extension)) {
    content = Buffer.from(content.toString('utf8').replaceAll('\r', ''))
  }
  resources.push({
    name,
    aliases: [props.alias ?? []].flat(),
    kind: { mime: MIME_TYPES[extension] ?? 'application/octet-stream' },
    content: content.toString('base64'),
  })
}

const names = new Set(builtinScriptlets.map((scriptlet) => scriptlet.name))
for (const scriptlet of builtinScriptlets) {
  for (const dependency of scriptlet.dependencies ?? []) {
    if (!names.has(dependency)) {
      throw new Error(`${scriptlet.name} needs the missing ${dependency}`)
    }
  }
  resources.push({
    name: scriptlet.name,
    aliases: scriptlet.aliases ?? [],
    kind: { mime: 'application/javascript' },
    content: Buffer.from(scriptlet.fn.toString()).toString('base64'),
    dependencies: scriptlet.dependencies ?? [],
  })
}

const output = fileURLToPath(new URL('ublock_resources.json', import.meta.url))
fs.writeFileSync(output, JSON.stringify(resources, null, 1) + '\n')
console.log(`${resources.length} resources written`)
