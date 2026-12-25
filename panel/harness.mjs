// 🐋 harness.mjs - the part of DeepSeek Harness (dsh) that cece prepares: its profiles use cece's models and cece's own
// plugins, and its plugins are listed, switched on and off, added and removed.  cece runs it with the Node it downloads
// for the harness:   node harness.mjs '{"accion": "preparar", ...}'   → one line of JSON.
// It never touches what the user configures in the harness: only the rows and providers called «cece».
import { spawn, spawnSync } from 'node:child_process'
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { delimiter, dirname, join } from 'node:path'
import { pathToFileURL } from 'node:url'

const p = JSON.parse(process.argv[2] ?? '{}')
const app = p.app, casa = p.casa
const requerir = createRequire(join(app, 'package.json'))
const YAML = requerir('yaml')
const dsh = join(app, 'node_modules', '@deepseek-ai', 'dsh', 'lib', 'bin.js')
const version = JSON.parse(readFileSync(join(app, 'node_modules', '@deepseek-ai', 'dsh', 'package.json'), 'utf8')).version
const oficiales = await import(pathToFileURL(join(app, 'node_modules', '@deepseek-ai', 'dsh-official-bundles', 'lib', 'index.js')))
const NOMBRE = /^(@[a-z0-9~][a-z0-9._~-]*\/)?[a-z0-9~][a-z0-9._~-]*(@[A-Za-z0-9.^~+-]+)?$/
// What cece switches on the first time: all of them official and part of the harness.
const DE_SERIE = ['@deepseek-ai/dsh-client-ui-connectors', '@deepseek-ai/dsh-experimental-plugin-market-bundle',
  '@deepseek-ai/dsh-experimental-terminal-bundle', '@deepseek-ai/dsh-experimental-session-search']

const perfil = n => join(casa, 'profiles', n)
const leer = f => JSON.parse(readFileSync(f, 'utf8'))
const guardar = (f, j) => writeFileSync(f, JSON.stringify(j, null, 2) + '\n')
const paquete = n => join(perfil(n), 'package.json')
const sinVersion = x => x.replace(/(?<=.)@[^/]*$/, '')

// (its own home, its own Node and pnpm, and no telemetry)
const { Path: _, ...resto } = process.env
const entorno = { ...resto, DSH_HOME: casa, DSH_TELEMETRY_DISABLED: '1', CECE_API_KEY: p.clave || process.env.CECE_API_KEY || 'cece-local',
  PATH: [dirname(process.execPath), join(app, 'node_modules', '.bin'), process.env.PATH ?? process.env.Path ?? ''].join(delimiter) }

function correr(args) {
  const r = spawnSync(process.execPath, [dsh, ...args], { encoding: 'utf8', maxBuffer: 1 << 26, windowsHide: true, cwd: casa, env: entorno })
  return { ok: r.status === 0, texto: ((r.stdout ?? '') + (r.stderr ?? '') + (r.error ? String(r.error) : '')).trim() }
}

function crear(n) {
  if (existsSync(paquete(n))) return false
  mkdirSync(casa, { recursive: true })
  const r = correr(['--profile', n, '--dump-default-config'])
  if (!existsSync(paquete(n))) throw new Error('the harness could not create its profile: ' + r.texto.slice(-400))
  return true
}

// cordis.patch.yml, keeping comments and everything that isn't ours.
function parchear(n) {
  const f = join(perfil(n), 'cordis.patch.yml')
  const doc = YAML.parseDocument(existsSync(f) ? readFileSync(f, 'utf8') : '[]', { logLevel: 'silent' })
  if (doc.errors.length || (doc.contents && !YAML.isSeq(doc.contents))) throw new Error('cordis.patch.yml of the profile «' + n + '» has an error: fix it or delete it')
  if (!doc.contents) doc.contents = doc.createNode([])
  doc.contents.flow = false
  const fila = id => {
    let x = doc.contents.items.find(i => YAML.isMap(i) && i.get('id') === id)
    if (!x) { x = doc.createNode({ id }); doc.contents.add(x) }
    return x
  }
  const modelos = p.modelos.map(m => ({
    id: m.id, ...(m.nombre ? { name: m.nombre } : {}), contextWindow: m.contexto, maxTokens: Math.max(1024, Math.min(16384, Math.floor(m.contexto / 4))),
    input: m.vision ? ['text', 'image'] : ['text'],
  }))
  // (one local model answers one thing at a time, and reading a long prompt can take minutes: no hurry)
  fila('llm-pi-ai').setIn(['config', 'providers', 'cece'], doc.createNode({
    displayName: 'Cece (this computer)', apiKeyEnv: 'CECE_API_KEY', api: 'openai-completions', baseURL: p.base + '/v1', timeoutMs: 3600000, streamIdleTimeoutMs: 3600000, models: modelos }))
  if (!doc.contents.items.some(i => YAML.isMap(i) && i.get('id') === 'agent-default-model'))
    fila('agent-default-model').set('config', doc.createNode({ provider: 'cece', model: modelos[0].id }))
  const antes = doc.contents.items.find(i => YAML.isMap(i) && i.get('id') === 'mcp-manager')?.getIn(['config', 'servers', 'cece', 'enabled'])
  if (n === 'web')
    fila('mcp-manager').setIn(['config', 'servers', 'cece'], doc.createNode({
      transport: 'stdio', command: p.programa, args: ['mcp'], env: p.cece_home ? { CECE_HOME: p.cece_home } : {}, cwd: '', url: '', headers: {},
      enabled: antes ?? true, startupTimeoutMs: 60000, toolLoading: 'eager' }))
  writeFileSync(f, doc.toString({ lineWidth: 0 }))
}

const en = x => (typeof x === 'string' ? x : x?.en ?? '')
function ficha(nombre) {
  const cat = [...oficiales.OFFICIAL_ON_DEMAND_CATALOG, ...oficiales.OFFICIAL_CONNECTOR_CATALOG].find(x => x.packageName === nombre)
  if (cat) return { titulo: en(cat.meta.title), descripcion: en(cat.meta.description) }
  for (const raiz of [join(perfil('web'), 'node_modules'), join(app, 'node_modules')]) {
    const d = join(raiz, ...nombre.split('/'))
    if (!existsSync(join(d, 'package.json'))) continue
    const j = leer(join(d, 'package.json'))
    let m = {}
    try { m = leer(join(d, 'locale', 'en.json')) } catch {}
    const t = m.meta ?? m
    return { titulo: en(t.title) || nombre, descripcion: en(t.description) || j.description || '', version: j.version }
  }
  return { titulo: nombre, descripcion: '' }
}
function lista() {
  const j = leer(paquete('web'))
  const activos = j.dsh?.profile?.bundles ?? [], puestos = Object.keys(j.dependencies ?? {})
  const ocultos = new Set([...oficiales.HIDDEN_BUNDLES, ...oficiales.DESKTOP_ONLY_BUNDLES])
  const incluidos = oficiales.OPTIONAL_BUNDLES.filter(x => !ocultos.has(x))
  const aparte = [...oficiales.ON_DEMAND_BUNDLES, ...oficiales.CONNECTOR_BUNDLES]
  const todos = [...new Set([...incluidos, ...aparte, ...puestos, ...activos.filter(x => !ocultos.has(x))])]
  return todos.map(nombre => ({ nombre, ...ficha(nombre), activo: activos.includes(nombre), instalado: incluidos.includes(nombre) || puestos.includes(nombre),
    oficial: incluidos.includes(nombre) || aparte.includes(nombre), quitable: puestos.includes(nombre) }))
}
// «terminal» → @deepseek-ai/dsh-experimental-terminal-bundle, if only one matches.
function buscar(t) {
  const l = lista(), q = sinVersion(t).toLowerCase()
  const x = l.filter(i => i.nombre === q)
  const y = x.length ? x : l.filter(i => i.nombre.toLowerCase().includes(q) || i.titulo.toLowerCase().includes(q))
  if (y.length === 1) return y[0]
  throw new Error(y.length ? '«' + t + '» could be: ' + y.map(i => i.nombre).join(', ') : 'there is no plugin called «' + t + '»')
}
function encender(nombre, si) {
  const j = leer(paquete('web'))
  j.dsh ??= {}; j.dsh.profile ??= {}
  const b = (j.dsh.profile.bundles ?? []).filter(x => x !== nombre)
  if (si) b.push(nombre)
  j.dsh.profile.bundles = b
  guardar(paquete('web'), j)
}
function instalar(spec) {
  if (!NOMBRE.test(spec)) throw new Error('that is not the name of an npm package')
  const nombre = sinVersion(spec), antes = leer(paquete('web'))
  const oficial = [...oficiales.ON_DEMAND_BUNDLES, ...oficiales.CONNECTOR_BUNDLES].includes(nombre)
  const r = correr(['plugin', '--profile', 'web', 'add', oficial && spec === nombre ? nombre + '@' + version : spec])
  const j = leer(paquete('web'))
  if (!r.ok || !j.dependencies?.[nombre]) { guardar(paquete('web'), antes); throw new Error('could not install it: ' + r.texto.slice(-500)) }
  if (!leer(join(perfil('web'), 'node_modules', ...nombre.split('/'), 'package.json')).dsh?.bundle) {
    correr(['plugin', '--profile', 'web', 'remove', nombre])
    throw new Error('«' + nombre + '» is not a plugin of DeepSeek Harness')
  }
  if (!j.dsh.profile.bundles.includes(nombre)) encender(nombre, true)
  return nombre
}

// The web UI, or one task: the harness itself, until it ends (or cece stops it).
if (p.accion === 'web' || p.accion === 'tarea') {
  const args = p.accion === 'web' ? ['web', '--no-open', '--port', String(p.puerto ?? 3080)] : ['headless', p.tarea]
  const h = spawn(process.execPath, [dsh, ...args], { stdio: ['ignore', 'inherit', 'inherit'], windowsHide: true, cwd: p.carpeta || casa, env: entorno })
  for (const s of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(s, () => h.kill(s === 'SIGHUP' ? 'SIGTERM' : s))
  process.exit(await new Promise(r => { h.on('exit', c => r(c ?? 1)); h.on('error', e => { console.error(String(e)); r(1) }) }))
}

let salida
try {
  const nuevo = crear('web')
  if (nuevo) for (const x of DE_SERIE) if (oficiales.OPTIONAL_BUNDLES.includes(x)) encender(x, true)
  if (p.accion === 'preparar') {
    crear('headless')
    parchear('web')
    parchear('headless')
    salida = { version }
  } else if (p.accion === 'lista') salida = { version, plugins: lista() }
  else if (p.accion === 'encender' || p.accion === 'apagar') {
    const x = buscar(p.plugin)
    if (p.accion === 'encender' && !x.instalado) instalar(x.nombre)
    else encender(x.nombre, p.accion === 'encender')
    salida = { plugin: x.nombre }
  } else if (p.accion === 'anadir') salida = { plugin: instalar(p.plugin) }
  else if (p.accion === 'quitar') {
    const x = buscar(p.plugin)
    if (x.quitable) {
      const r = correr(['plugin', '--profile', 'web', 'remove', x.nombre])
      if (!r.ok) throw new Error('could not remove it: ' + r.texto.slice(-400))
    }
    encender(x.nombre, false)
    salida = { plugin: x.nombre }
  } else throw new Error('unknown action')
  salida.ok = true
} catch (e) {
  salida = { ok: false, error: String(e?.message ?? e) }
}
console.log('\nCECE ' + JSON.stringify(salida))
