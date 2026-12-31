import fs from 'node:fs';
import path from 'node:path';
import {spawn} from 'node:child_process';
import assert from 'node:assert/strict';

const cwd=path.resolve('work/server'), test=process.argv[2];
assert.equal(fs.realpathSync.native(cwd).toLowerCase(),cwd.toLowerCase());
const config=fs.readFileSync(path.join(cwd,'server.properties'),'utf8').split(/\r?\n/);
for (const s of ['server-name=SArenaBuilder-Offline-Test','level-name=ArenaFixture','online-mode=true',
    'enable-lan-visibility=false','allow-list=true','server-port=59941','server-portv6=59942']) assert(config.includes(s));
assert.deepEqual(JSON.parse(fs.readFileSync(path.join(cwd,'allowlist.json'))),[]);
assert.deepEqual(fs.readdirSync(path.join(cwd,'mods')).sort(),['LeviLamina','SArenaBuilder']);
assert(['bay','jiuli','arena','undo','resume','rotate','release','export'].includes(test));
const dest=path.join(cwd,'mods','SArenaBuilder');
for (const f of ['manifest.json','SArenaBuilder.dll'])
    fs.copyFileSync(path.join('bin/SArenaBuilder',f),path.join(dest,f));
const env={...process.env};
delete env.SAB_CASE;
delete env.SAB_PAUSE;
if(test!=='release')env.SAB_CASE=test;
if(process.argv.includes('pause'))env.SAB_PAUSE='1';
const app=spawn(path.join(cwd,'bedrock_server_mod.exe'),[],{cwd,env,windowsHide:true,stdio:'pipe'});
let ending=false,ok=false,failed=false;
function stop(){if(!ending){ending=true;app.stdin.write('stop\r\n');}}
const timer=setTimeout(stop,test==='release'?45000:600000);
function recv(data){
  for(const line of data.toString().replace(/\x1b\[[\d;]*m/g,'').split(/\r?\n/)){
    if(/SArena|sbuild|Server started|Version:|ERR|FTL|WRN|exception|shutdown/i.test(line)) console.log(line.slice(0,1000));
    if(/FTL|ERROR | ERR |中止|Exception|无法加载/i.test(line)){failed=true;stop();}
    if(line.includes('Server started') && test==='release')setTimeout(()=>app.stdin.write('help sbuild\r\n'),1500);
    if(/导入完成|撤销完成|FIXTURE_PAUSED|导出完成/.test(line) || test==='release' && line.includes('- /sbuild')){
        ok=true;setTimeout(stop,500);
    }
  }
}
app.stdout.on('data',recv);app.stderr.on('data',recv);
app.on('exit',n=>{clearTimeout(timer);console.log({exit:n,ok,failed});process.exitCode=ok&&!failed&&!n?0:1});
