// SPDX-License-Identifier: GPL-2.0-only
// Run the real shared UI script against a small DOM model, with no browser/USB.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
const html = fs.readFileSync(path.join(__dirname, '../apextx-updater.html'), 'utf8');
const elements = new Map();
function element() {return {dataset:{},style:{},files:[],children:[],classList:{values:new Set(),toggle(k,on){on?this.values.add(k):this.values.delete(k);}},setAttribute(k,v){this[k]=v;},appendChild(child){child.parentElement=this;this.children.push(child);},replaceChildren(...children){this.children=children;this.firstElementChild=children[0];},textContent:'',hidden:false,disabled:false,checked:false};}
for (const match of html.matchAll(/id="([^"]+)"/g)) elements.set('#'+match[1],element());
elements.get('#copyRfAssets').checked=true;
const translations = [...html.matchAll(/data-k="([^"]+)"/g)].map(m=>Object.assign(element(),{dataset:{k:m[1]}}));
const langs = ['en','es','de','cn'].map(lang=>Object.assign(element(),{dataset:{lang}}));
const modes = ['update','components','recover'].map(mode=>Object.assign(element(),{dataset:{mode}}));
const radios = ['NB4','NB4+'].map(value=>Object.assign(element(),{value}));
const document = {documentElement:{dataset:{platform:'darwin'}},
 createElement:element,
 getElementById(id) {return elements.get('#'+id);},
 querySelector(selector) {return elements.get(selector)||(selector.endsWith(':checked')?radios.find(r=>r.checked):null);},
 querySelectorAll(selector) {
  return selector==='[data-k]'?translations:selector==='#lang button'?langs:selector==='#tabs button'?modes:
   selector==='input[name="radioVariant"]'?radios:[...modes,...radios,elements.get('#rconfirm')];
 }};
let calls=[],pickedPath=null,storageView=null,confirmRemoval=false;
const context=vm.createContext({document,navigator:{language:'es'},localStorage:{getItem(){return null;},setItem(){}},
 TextDecoder,URLSearchParams,confirm:()=>confirmRemoval,console,setTimeout(){},fetch:async(url,options)=>{calls.push({url,options});return {ok:true,json:async()=>url==='/api/components/pick'?{path:pickedPath}:url.startsWith('/api/storage?')?storageView:url==='/api/storage/remove'?{backup:'/private/backup/es'}:{}};}});
const script=html.split('<script>')[1].split('</script>')[0].replace('applyLang(pick());poll();','applyLang(pick());');
vm.runInContext(script,context);
const run=code=>vm.runInContext(code,context);
const get=id=>elements.get('#'+id);
assert.equal(document.documentElement.lang,'es','Default to the system language');
assert.equal(run("localStorage.getItem=()=> 'de';pick()"),'de','Honor an explicitly chosen language');
assert.equal(run("localStorage.getItem=()=>null;navigator.language='de-DE';pick()"),'de');
assert.equal(run("navigator.language='fr-FR';pick()"),'en','Fall back to English for unsupported system languages');
assert.equal(run("navigator.language='zh-CN';pick()"),'cn');
for(const language of ['en','es','de','cn']) {
 assert.deepEqual(run('Object.keys(T.'+language+').sort()'),run('Object.keys(T.en).sort()'));
 for(const key of run('Object.keys(T.en)')) {
  assert.deepEqual(run('T.'+language+'['+JSON.stringify(key)+'].match(/\\{\\w+\\}/g)'),
                   run('T.en['+JSON.stringify(key)+'].match(/\\{\\w+\\}/g)'),language+': '+key);
 }
}
run("navigator.language='es';applyLang(pick())");
// Changing workspaces preserves the editor document and firmware subsection.
run("setMode('components');setMode('editor')");
assert.equal(document.documentElement.dataset.workspace,'editor');
assert.equal(get('workspaceTitle').textContent,run('T.es.editorTitle'));
assert.equal(get('editorTab')['aria-pressed'],'true');
const editorURL=get('editorFrame').src;
get('firmwareNav').onclick();
assert.equal(run('mode'),'components');
assert.equal(document.documentElement.dataset.workspace,'firmware');
get('editorTab').onclick();
assert.equal(get('editorFrame').src,editorURL,'Returning to the editor must not reload pending drafts');
run("applyLang('de')");assert.equal(get('workspaceTitle').textContent,run('T.de.editorTitle'));
run("applyLang('es');setMode('update')");
const offer={id:42,target:1,version:'0.1.0-alpha.4',prerelease:true,url:'https://github.com/',decision:'available'};
const device={state:'ready',target:1,serial:'A',model:'NB4',version:'0.1.0-alpha.3'};
function state(device,release=offer,extra={}) {run('snapshot='+JSON.stringify({device,release,...extra})+';running=!!snapshot.running;render();');}
assert.equal(calls.length,0,'Rendering must not initiate a transfer');
for(const status of ['absent','multiple','recovery','error']) {
 state({state:status,message:'USB error'},null);
 assert.equal(get('upgrade').disabled,true,status);
 assert.equal(get('start').disabled,true,status);
}
state(device);
assert.equal(get('upgrade').disabled,false);
assert.equal(get('readComponents').disabled,true,'Update mode must not receive serial inventory frames');
state({...device,state:'normal'});
assert.equal(get('readComponents').disabled,true,'Ordinary serial/debug mode is not maintenance');
state({...device,state:'normal',maintenance:true});
assert.equal(get('readComponents').disabled,false);
assert.equal(get('deviceTitle').textContent,'Modo ApexTX Flasher conectado');
assert.equal(get('deviceHelp').textContent,run('T.es.maintenanceHelp'));
assert.equal(calls.length,0,'Selecting maintenance never installs firmware');
state(device);
assert.equal(get('upgrade').textContent,'Actualizar a 0.1.0-alpha.4');
assert.equal(get('previewBadge').hidden,false);
state({...device,development:true});
assert.equal(get('installedVersion').textContent,'0.1.0-alpha.3 · dev');
assert.equal(get('upgrade').disabled,false,'A newer release can replace an older development build on explicit request');
for(const decision of ['current','ahead','development']) {
 state(device,{...offer,decision});
 assert.equal(get('upgrade').disabled,true,decision);
 assert.notEqual(get('upgrade').textContent,'Esperando a tu emisora');
}
state({...device,version:null},{...offer,decision:'unknown'});
assert.equal(get('installedVersion').textContent,'No disponible');
assert.equal(get('upgrade').textContent,'Instalar 0.1.0-alpha.4');
assert.equal(get('deviceHelp').textContent,'Tu emisora está lista. Mantenla encendida y conectada.','Do not show legacy-bootloader compatibility prose in the normal update UI');
assert.equal(get('releaseHelp').textContent.includes('Este bootloader'),false,'Do not repeat the unknown-version explanation');
state(device,null,{release_error:'offline'});
get('file').files=[{name:'firmware.bin',size:2097152}];
run('render()');
assert.equal(get('start').disabled,false,'Offline release lookup must preserve manual loading');
state({...device,state:'normal',maintenance:true},null);
assert.equal(get('start').disabled,false,'A local file can restart the selected radio from Maintenance');
state(device,null,{application_verification:true});
assert.equal(get('start').disabled,true,'An unconfirmed write must be checked before sending another image');
state(device,offer,{running:true});
assert.equal(get('upgrade').disabled,true);
assert.equal(get('start').disabled,true);
assert.equal(get('preview').disabled,true);
assert.equal(get('rstart').disabled,true);
assert.equal(modes.every(m=>m.disabled),true);
assert.equal(get('editorTab').disabled,true);assert.equal(get('firmwareNav').disabled,true);
run("setMode('editor')");assert.equal(run('mode'),'update','An active transfer prevents workspace changes');
assert.equal(run("operationMessage({message:'Firmware verified. Confirm that the radio has returned to the home screen.',progress:100})"),'Firmware verificado. Comprueba que tu emisora muestra la pantalla de Inicio.');
state(device);
const bootOffer={...offer,decision:'bootloader',bootloader:1};
const plan={serial:'A',target:1,model:'NB4',version:'0.1.0-alpha.3',ready:false};
state(device,bootOffer);
assert.equal(get('bootloaderNotice').hidden,false);
assert.equal(get('upgrade').disabled,false);
assert.equal(get('upgrade').textContent,'Preparar instalación completa · 0.1.0-alpha.4');
for(const status of ['absent','recovery','multiple']) {
 state({state:status,serial:status==='recovery'?'B':undefined},bootOffer,{bootloader_install:plan,operation:'prepare_bootloader'});
 assert.equal(get('bootloaderGuide').hidden,false,'Guide survives the deliberate disconnect');
 assert.equal(get('bootloaderInstall').disabled,true,'Wait for the pinned radio in DFU');
 assert.equal(get('upgrade').hidden,true);
 assert.equal(get('preview').disabled,true);
 assert.equal(get('transfer').hidden,true,'A prepared download is not a completed installation');
}
state({state:'recovery',serial:'A'},bootOffer,{bootloader_install:{...plan,ready:true}});
assert.equal(get('bootloaderInstall').disabled,false);
assert.equal(get('bootloaderInstall').textContent,'Respaldar e instalar en Noble NB4');
assert.equal(calls.length,0,'Detecting DFU must never initiate an installation');
const components={id:'a'.repeat(32),serial:'A',target:1,package_version:'0.1.0-alpha.6',directory:'/private/session',backup:'/private/backup',approved:true,outcome:'partial',rf_assets:true,bootloader:{state:'current',current:1,proposed:1},
 selected:{application:true,module:true,receiver:true,resources:true,audio:false},steps:{application:{state:'current'},module:{state:'current',image:0,current:65569,proposed:65569,write_supported:false},receiver:{state:'pending'},resources:{state:'ready'},audio:{state:'deferred'}}};
state({...device,state:'normal',mode:'maintenance',maintenance:true},offer,{integrated:components});
assert.equal(get('stage_module').disabled,false,'Verified staging is a separate non-installing action');
assert.equal(get('install_module').disabled,true,'A normal build cannot install unqualified RF');
assert.equal(get('stage_receiver').disabled,true,'An unidentified receiver remains pending');
assert.equal(get('componentBackup').disabled,true,'Complete backup needs ROM DFU');
assert.equal(get('componentPackageDetails').open,false,'A prepared package is collapsed to keep the plan visible');
state({...device,state:'normal',mode:'maintenance',maintenance:true,serial:'B'},offer,{integrated:components});
assert.equal(get('componentPlan').hidden,true,'A plan for another transmitter must stay in saved plans');
assert.equal(get('componentSavedPlanNotice').hidden,false);
assert.equal(calls.length,0,'Rendering a plan cannot start a component operation');
state(device,offer,{integrated:{...components,rf_assets:false,bootloader:{state:'pending',proposed:1}}});
assert.equal(get('componentRead').disabled,false,'Update can read bootloader requirements without serial commands');
assert.equal(get('install_application').disabled,true,'Unknown bootloader requirements must be reviewed first');
state({...device,state:'normal',maintenance:true},offer,{integrated:{...components,rf_assets:false}});
assert.equal(get('stage_module').disabled,true,'A package without RF assets cannot prepare RF');
get('componentOnlineAudio').value='es';
state({...device,state:'normal',maintenance:true},{...offer,version:components.package_version,audio_languages:['es']},{integrated:components});
assert.equal(get('componentDownloadAudio').disabled,false,'One explicitly selected release voice pack can be prepared');
assert.equal(get('audioLanguage_en').disabled,true,'Only packs published for this release are offered');
state(device,offer,{integrated:components});
assert.equal(get('componentOnlineAudioBox').hidden,true,'Another release cannot replace the reviewed voice pack');
const rom={state:'recovery',serial:'A'};
const factory={...components,first_installation:true,factory_qualified:true,factory_backup_captured:true,
 selected:{...components.selected,module:false,receiver:false},
 steps:{...components.steps,application:{state:'pending'}}};
state(rom,null,{integrated:{...factory,factory_qualified:false}});
assert.equal(get('componentRomChoice').hidden,false);
assert.equal(get('install_application').disabled,true,'An unqualified factory install must be blocked');
assert.equal(get('componentInstallFactory').disabled,true);
assert.equal(get('componentRestoreFactory').disabled,true);
assert.equal(get('componentRestoreNor').hidden,true,'Factory backups use the complete restore flow');
for(const target of [1,2]){
 state(rom,null,{integrated:{...factory,target,factory_qualified:false,factory_preview:true}});
 assert.equal(get('componentFactoryPreview').hidden,false,'The trial is labelled separately from qualification');
 assert.equal(get('componentInstallFactory').disabled,false);
 assert.equal(get('componentRestoreFactory').disabled,false);
}
state(rom,null,{integrated:{...factory,factory_backup_captured:false}});
assert.equal(get('install_application').disabled,true,'An attached factory backup alone cannot authorize installation');
state(rom,null,{integrated:factory});
assert.equal(get('install_application').disabled,false);
assert.equal(get('componentInstallFactory').disabled,false);
assert.equal(get('componentAdvancedReview').hidden,true,'The first install has dedicated controls');
assert.equal(get('componentApproval').parentElement,get('componentFactoryReview'));
assert.equal(get('select_module').disabled,true,'Factory installation preserves the RF module');
state(rom,null,{integrated:{...factory,factory_restoration:{state:'reconnect_rom'}}});
assert.equal(get('componentRestoreFactory').disabled,false);
assert.equal(get('componentRestoreFactory').textContent,run('T[lang].wizardRestoreContinue'));
assert.equal(get('componentFactoryStep').textContent,run('T[lang].wizardRestoreStepInternal'));
assert.equal(get('componentOutcome').textContent.includes(run('T[lang].wizardRestoreBetweenSteps')),true);
assert.equal(get('install_application').disabled,true,'Never install while factory restoration is pending');
const savedApex={...factory,system_backups:{apextx:{path:'/private/apextx'}}};
state(rom,null,{integrated:{...savedApex,outcome:'factory_restored',
 factory_restoration:{state:'complete',destination:'flysky'}}});
assert.equal(get('componentRestoreFactory').hidden,true);
assert.equal(get('componentRestoreApex').hidden,false,'The saved ApexTX state is available after restoring FlySky');
state(rom,null,{integrated:{...savedApex,outcome:'recovery_required',
 factory_restoration:{state:'reconnect_for_nor',destination:'apextx'}}});
assert.equal(get('componentRestoreFactory').hidden,true);
assert.equal(get('componentRestoreApex').textContent,run('T[lang].wizardRestoreApexContinue'));
assert.equal(get('componentFactoryStatus').textContent,run('T[lang].wizardRestoreBackupReady'));
assert.equal(get('componentFactoryStep').textContent,run('T[lang].wizardRestoreStepNor'));
const interrupted={...factory,approved:false,outcome:'recovery_required',
 factory_restoration:{state:'recovery_required',destination:'flysky',interrupted_phase:'restoring_internal'}};
state({state:'absent'},null,{integrated:interrupted});
assert.equal(get('componentPlan').hidden,false,'An interrupted plan explains how to reconnect after restarting Flasher');
assert.equal(get('componentRestoreFactory').disabled,true);
assert.equal(get('componentFactoryStatus').textContent,run('T[lang].wizardRestoreRecoveryInternal'));
state(rom,null,{integrated:interrupted});
assert.equal(get('componentPackageLabel').textContent,run('T[lang].wizardRecoveryPackage'));
assert.equal(get('componentPackage').disabled,false);
state({...rom,serial:'B'},null,{integrated:factory});
assert.equal(get('componentPlan').hidden,true,'The restore plan is only shown for the backed-up radio');
state(device);
for(const language of ['en','es','de']) {
 run(`applyLang('${language}')`);
 assert.equal(get('upgrade').textContent.includes('0.1.0-alpha.4'),true);
 assert.equal(translations.every(e=>e.textContent.length>0),true,'Every visible translation has text');
 assert.equal(run("componentError('The installed image does not identify supported hardware. No RAM agent was loaded.')===T[lang].wizardErrorUnknownFirmware"),true);
 assert.equal(run("componentError('USB communication with the NOR restore agent was interrupted.')===T[lang].wizardRestoreUsbInterrupted"),true);
 assert.equal(run("operationMessage({message:'Waiting for the radio to finish writing flash...',progress:65})===T[lang].flashBusy"),true);
 assert.equal(run("operationMessage({operation:'upgrade',message:'Installed firmware verified.',progress:100,rf_assets_skipped_for_space:true})===T[lang].installedVerified+' '+T[lang].rfAssetsSkippedForSpace"),true);
 assert.equal(run("operationMessage({operation:'recover',message:'Installation complete and verified. The radio is starting automatically.',progress:100})===T[lang].rautoDone"),true);
 assert.equal(run("operationMessage({operation:'recover',message:'Erasing flash 25%',progress:30})===T[lang].rerase"),true);
 assert.equal(run("T[lang].rduration.includes('5') && T[lang].rduration.includes('10')"),true);
 assert.equal(run("T[lang].dfuStep2.includes('USB') && T[lang].dfuStep2.includes('Update')"),true);
 assert.equal(run("operationMessage({operation:'bootloader',message:'Installation complete and verified. The radio is starting automatically.',progress:100})===T[lang].rautoDone"),true);
 for(const [detail,key] of [['The radio was writing flash memory.','usbLostInstalling'],['The firmware was already written and verified.','usbLostVerified'],['No flash memory had been written yet.','usbLostTransfer']]) {
  const status={error:true,message:'The USB connection to the radio was lost. '+detail+' ([Errno 5] Input/Output Error)'};
  assert.equal(run(`operationMessage(${JSON.stringify(status)})===T[lang].${key}`),true,'USB advice must be localized and specific to the installation phase');
 }
}
(async()=>{
 run("setMode('recover')");
 state({state:'absent'},null,{integrated:factory});
 get('factoryComponents').onclick();
 assert.equal(run('mode'),'factory');
 assert.equal(get('workspaceTitle').textContent,run('T[lang].wizardFactoryTitle'));
 assert.equal(get('componentDownload').disabled,true,'Wait for an identified radio in ROM DFU');
 assert.equal(get('componentPlan').hidden,true,'A saved plan is hidden until its radio is identified');
 assert.equal(get('componentPackageDetails').open,true);
 assert.equal(get('componentSavedPlanNotice').hidden,false);
 await get('componentBackup').onclick();
 assert.equal(calls.length,0,'A saved plan cannot trigger backup without its radio');

 state({state:'error',message:'USB descriptors unavailable'},null,{integrated:factory});
 assert.equal(get('componentRomInstructions').textContent,'USB descriptors unavailable');
 assert.equal(get('componentPlan').hidden,true);

 state(rom,null);
 get('componentRomModel').value='';
 get('componentRomModel').onchange();
 assert.equal(get('componentRomModelRow').hidden,true,'The first-install assistant detects the actual model');
 assert.equal(get('componentDownload').disabled,false,'One ROM DFU radio is enough to start model detection');
 assert.equal(get('componentPackage').disabled,false,'An existing package can be selected offline');
 get('componentRomModel').value='2';
 get('componentRomModel').onchange();
 assert.equal(get('componentDownload').textContent,run('T[lang].wizardFactoryDownloadBackup'));
 assert.equal(calls.length,0,'Entering the wizard and selecting a model do not start a backup');
 await get('componentDownload').onclick();
 assert.equal(calls.length,1);
 assert.equal(calls[0].url,'/api/components/download');
 assert.deepEqual(JSON.parse(calls[0].options.body),{serial:'A',create_backup:true});

 state(rom,null,{integrated:{...factory,backup:null,approved:false,factory_backup_captured:false}});
 assert.equal(get('componentBackupDetails').open,true,'An interrupted backup can be retried from the saved plan');
 assert.equal(get('componentAdvancedReview').hidden,true,'Show the backup first in the guided flow');
 assert.equal(get('componentInstallFactory').disabled,true,'An incomplete backup cannot enable installation');
 state(rom,null,{integrated:{...factory,approved:false}});
 assert.equal(get('componentInstallFactory').disabled,true,'A completed backup still requires explicit approval');
 assert.equal(get('componentRestoreFactory').hidden,true,'The first install does not offer a rollback before it has written anything');
 assert.equal(calls.length,1,'Preparing the backup never requests an install');

 state({state:'absent'},null,{integrated:factory,operation:'components',serial:'A',progress:100});
 assert.equal(get('componentPlan').hidden,false,'Keep reconnect instructions for the current plan');
 assert.equal(get('componentRestoreFactory').disabled,true,'Reconnect the original radio before restoring');
 await get('componentInstallFactory').onclick();
 assert.equal(calls.length,1,'Nothing starts while waiting for the original radio');

 state({...rom,serial:'B'},null,{integrated:factory});
 assert.equal(get('componentDownload').disabled,false,'The guided flow can read the model of the newly connected radio');
 assert.equal(get('componentPlan').hidden,true,'Hide the other radio’s plan when preparing a backup');
 assert.equal(get('componentSavedPlanNotice').hidden,false);
 assert.equal(get('componentPackageDetails').open,true);
 run("setMode('components')");
 state(rom,null);
 get('componentRomModel').value='2';
 get('componentRomModel').onchange();
 await get('componentDownload').onclick();
 assert.deepEqual(JSON.parse(calls[1].options.body),{serial:'A',target:2},'Regular Components downloads remain prepare-only');
 calls=[];
 run("setMode('factory')");
 const installedFactory={...factory,steps:{...factory.steps,application:{state:'complete'}}};
 state(rom,null,{integrated:installedFactory,saved_backup:'found',native_picker:true});
 assert.equal(get('componentSavedPlanNotice').textContent,run('T[lang].wizardFindFound'));
 assert.equal(get('componentFileFallback').hidden,true);
 assert.equal(get('componentRestoreFactory').disabled,false);
 assert.equal(get('componentDownloadBackup').disabled,false);
 assert.equal(calls.length,0,'Finding a backup does not restore anything');
 state(rom,null,{saved_backup:'missing',native_picker:true});
 assert.equal(get('componentFileFallback').hidden,false);
 assert.equal(get('componentSessionManual').hidden,true);
 await get('componentSessionBrowse').onclick();
 assert.equal(calls.length,1,'Canceling the file dialog does not open a backup');
 pickedPath='/private/copy/backup.json';
 await get('componentSessionBrowse').onclick();
 assert.equal(calls[2].url,'/api/components/open');
 assert.deepEqual(JSON.parse(calls[2].options.body),{path:pickedPath,serial:'A'});
 assert.equal(calls.some(c=>c.url==='/api/components/action'),false);
 state({state:'absent'},null,{integrated:{...factory,exported_backup:'/private/export'},operation:'components',serial:'A',native_picker:true});
 assert.equal(get('componentExportResult').textContent.includes('/private/export'),true);
 assert.equal(get('componentExportResult').hidden,false);
 calls=[];
 await get('componentDownloadBackup').onclick();
 assert.equal(calls.length,1,'Download the saved backup without opening a folder picker');
 assert.equal(calls[0].url,'/api/components/export-backup');
 assert.deepEqual(JSON.parse(calls[0].options.body),{id:factory.id});
 run("setMode('update')");
 state(device);
 get('preview').checked=false;
 await get('preview').onchange();
 assert.equal(get('preview').checked,false,'Channel choice must not flash back during its request');
 calls=[];
 await get('upgrade').onclick();
 assert.equal(calls.length,1);
 assert.equal(calls[0].url,'/api/upgrade');
 assert.deepEqual(JSON.parse(calls[0].options.body),{serial:'A',target:1,release_id:42});
 assert.equal(get('upgrade').disabled,true);
 calls=[];
 const maintenance={...device,state:'normal',maintenance:true};
 const receiverFiles=[{index:9,label:'FGr4B',bytes:32768}];
 state(maintenance,offer,{receiver_files:receiverFiles});
 assert.equal(get('receiverPanel').hidden,false);
 get('copyRfAssets').checked=false;
 await get('upgrade').onclick();
 assert.equal(JSON.parse(calls[0].options.body).copy_rf_assets,false);
 state(maintenance,{...offer,decision:'current'},{receiver_files:receiverFiles});
 get('receiverFile').value='9';get('receiverFile').onchange();
 assert.equal(get('upgrade').disabled,true);
 assert.equal(get('copyReceiverFile').disabled,false);
 await get('copyReceiverFile').onclick();
 assert.equal(calls.at(-1).url,'/api/receiver-file');
 assert.deepEqual(JSON.parse(calls.at(-1).options.body),{serial:'A',target:1,image:9});
 get('copyRfAssets').checked=true;
 calls=[];
 state(device,bootOffer);
 await get('upgrade').onclick();
 assert.equal(calls.length,1);
 assert.equal(calls[0].url,'/api/bootloader/prepare','A bootloader update first downloads and prepares; it must not use normal Update');
 calls=[];
 state({state:'recovery',serial:'A'},bootOffer,{bootloader_install:{...plan,ready:true}});
 await get('bootloaderInstall').onclick();
 assert.equal(calls.length,1);
 assert.equal(calls[0].url,'/api/bootloader/install');
 assert.deepEqual(JSON.parse(calls[0].options.body),{serial:'A',target:1,release_id:42});
 calls=[];
 state({state:'absent'},bootOffer,{bootloader_install:plan});
 await get('bootloaderCancel').onclick();
 assert.equal(calls[0].url,'/api/bootloader/cancel');
 calls=[];
 state(device, null);
 const image = new ArrayBuffer(2097152);
 get('file').files = [{name:'firmware.bin',size:image.byteLength,arrayBuffer:async()=>image}];
 await get('start').onclick();
 assert.equal(calls.length,1);
 assert.equal(calls[0].url,'/api/update');
 assert.equal(calls[0].options.body,image,'Read the local selection before giving it to the native webview network stack');
 assert.equal(calls[0].options.headers['X-ApexTX-Serial'],'A');
 calls=[];
 const appOffer={version:'1.4.0',state:'available',available:'1.5.0',notes:'<script>unsafe</script>',supported:true,compatible:true,preview:false,release_url:'https://github.com/GastonGelhorn/apextx/releases/tag/flasher-v1.5.0'};
 state(device,offer,{app_update:{...appOffer,hidden:true}});
 assert.equal(get('appDialog').open,undefined,'A snoozed or skipped offer never opens the dialog by itself');
 assert.equal(get('appShow').hidden,false,'A snoozed offer stays reachable from the top bar');
 assert.equal(get('appCheck').hidden,true,'The check button gives way to the update pill');
 state(device,offer,{app_update:appOffer});
 assert.equal(calls.length,0,'App detection and rendering never download or install');
 assert.equal(get('appInstall').disabled,false);
 assert.equal(get('appUpdateNotes').textContent,'<script>unsafe</script>','Notes are text, not executable HTML');
 assert.equal(get('appDialog').open,true,'An available app update opens the update dialog automatically');
 assert.equal(get('appReleaseLink').href,appOffer.release_url);
 assert.equal(get('appDialogLead').textContent.includes('1.5.0')&&get('appDialogLead').textContent.includes('1.4.0'),true);
 state(device,offer,{app_update:{...appOffer,hidden:true}});
 assert.equal(get('appDialog').open,false,'Remind me later closes the dialog');
 get('appShow').onclick();
 assert.equal(get('appDialog').open,true,'Show update reopens a snoozed offer');
 state(device,offer,{app_update:{...appOffer,hidden:true}});
 assert.equal(get('appDialog').open,true,'A dialog opened on request stays open while snoozed');
 state(device,offer,{app_update:{...appOffer,available:undefined,state:'current'}});
 assert.equal(get('appDialog').open,false,'No offer, no dialog');
 for(const blocked of [{...appOffer,blocked:true},{...appOffer,supported:false},{...appOffer,compatible:false}]){
  state(device,offer,{app_update:blocked});
  assert.equal(get('appInstall').disabled,true);
  await get('appInstall').onclick();
  assert.equal(calls.length,0);
 }
 state(device,offer,{app_update:appOffer});
 await get('appInstall').onclick();
 assert.equal(calls.length,1);
 assert.equal(calls[0].url,'/api/app-update/install');
 assert.deepEqual(JSON.parse(calls[0].options.body),{version:'1.5.0'},'Installation location is decided by the installer, not the user');
 calls=[];
 await get('appLater').onclick();
 assert.equal(calls[0].url,'/api/app-update/later');
 calls=[];
 await get('appSkip').onclick();
 assert.equal(calls[0].url,'/api/app-update/skip');
 state(device,offer,{app_update:{...appOffer,state:'downloading',progress:42}});
 assert.equal(get('appInstall').disabled,true);
 assert.equal(get('appUpdateStatus').textContent.includes('42'),true);
 assert.equal(get('appDialog').open,true,'Download progress is shown in the dialog');
 assert.equal(get('appDialogState').textContent.includes('42'),true);
 assert.equal(get('appLater').hidden&&get('appSkip').hidden,true,'A running download cannot be deferred');
 state(device,offer,{app_update:{...appOffer,state:'error',error:'App network unavailable'}});
 assert.equal(get('appDialogError').textContent,'App network unavailable');
 state(device,offer,{app_update:{version:'1.4.0',state:'error',error:'Offline',supported:true,preview:false}});
 assert.equal(get('appUpdateStatus').textContent.includes('1.4.0'),true);
 assert.equal(get('appCheck').hidden,false,'Manual check stays available after a failed automatic check');
 assert.equal(get('appDialog').open,false,'A failed automatic check never opens a dialog');
 calls=[];
 const current={version:'1.4.0',state:'current',supported:true,preview:false,checks:3};
 state(device,offer,{app_update:current});
 assert.equal(get('appDialog').open,false,'Up to date after an automatic check is only shown in the footer');
 await get('appCheck').onclick();
 assert.equal(calls[0].url,'/api/app-update/check');
 assert.equal(get('appDialog').open,true,'A requested check opens the dialog at once');
 assert.equal(get('appDialogProgress').hidden,false,'…in its checking state');
 assert.equal(get('appClose').hidden,true);
 state(device,offer,{app_update:current});
 assert.equal(get('appDialogProgress').hidden,false,'The previous result is not mistaken for the new check');
 state(device,offer,{app_update:{...current,state:'checking',checks:4}});
 assert.equal(get('appDialogProgress').hidden,false);
 state(device,offer,{app_update:{...current,checks:4}});
 assert.equal(get('appDialogProgress').hidden,true);
 assert.equal(get('appClose').hidden,false,'Up to date is announced in the dialog');
 assert.equal(get('appDialogLead').textContent.includes('1.4.0'),true);
 get('appClose').onclick();
 assert.equal(get('appDialog').open,false);
 await get('appCheck').onclick();
 state(device,offer,{app_update:{...current,state:'error',error:'Offline',checks:5}});
 assert.equal(get('appTryAgain').hidden,false,'A failed requested check offers a retry');
 assert.equal(get('appDialogError').textContent,'Offline');
 state(device,offer,{app_update:{...appOffer,checks:6}});
 assert.equal(get('appDialog').open,true,'An offer found by a requested check is shown');
 assert.equal(get('appInstall').hidden,false);
 assert.equal(get('appTryAgain').hidden,true);
 await get('appLater').onclick();
 state(device,offer,{app_update:{...appOffer,checks:6,hidden:true}});
 assert.equal(get('appDialog').open,false);
 assert.equal(get('start').disabled,false,'An app update check failure preserves local radio updating');
 calls=[];
 storageView={path:'SOUNDS',parent:'',total:8388608,free:524288,can_upload:true,radio:{serial:'A',target:'nb4'},
  entries:[{name:'es',path:'SOUNDS/es',folder:true,bytes:4194304,editable:true,stamp:'original'}]};
 state({...device,state:'normal',mode:'storage'},null);
 await get('storageTab').onclick();
 assert.equal(run('mode'),'storage');
 assert.match(get('storageCapacity').textContent,/512 KiB/);
 const remove=get('storageRows').children[0].children[2].children[0];
 await remove.onclick();
 assert.equal(calls.some(c=>c.url==='/api/storage/remove'),false,'Removing a file requires explicit confirmation');
 confirmRemoval=true;
 await remove.onclick();
 assert.deepEqual(JSON.parse(calls.find(c=>c.url==='/api/storage/remove').options.body),{serial:'A',target:'nb4',path:'SOUNDS/es',stamp:'original',confirmed:true});
 assert.match(get('storageResult').textContent,/backup\/es/);
 const uploadBytes=new ArrayBuffer(16);
 get('storageFile').files=[{name:'voice.wav',arrayBuffer:async()=>uploadBytes}];
 get('storageFile').onchange();
 await get('storageUpload').onclick();
 const upload=calls.find(c=>c.url.startsWith('/api/storage/upload?'));
 assert.match(upload.url,/folder=SOUNDS&name=voice\.wav$/);
 assert.equal(upload.options.body,uploadBytes);
 get('firmwareNav').onclick();
 assert.equal(run('mode'),'update');
 const trialElements = new Map([...elements].map(([key])=>[key,element()]));
 const trialContext = vm.createContext({document:{...document,
  getElementById:id=>trialElements.get('#'+id),querySelector:selector=>trialElements.get(selector)},
  navigator:{language:'es'},localStorage:{getItem(){return null;},setItem(){}},
  TextDecoder,console,setTimeout(){},fetch:async(url,options)=>{calls.push({url,options});return {ok:true,json:async()=>({})};}});
 vm.runInContext(script.replace('__TRIAL_BUILD__','1'),trialContext);
 const trial = id=>trialElements.get('#'+id);
 assert.equal(trial('workspaceTitle').textContent,'Probar ApexTX v2');
 assert.equal(trial('appCheck').hidden,true);
 assert.equal(trial('storageTab').hidden,true);
 assert.equal(trial('componentPackage').disabled,true);
 const prepared={...components,trial:true,first_installation:false,
  selected:{application:true,module:false,receiver:false,resources:false,audio:false},
  steps:{...components.steps,application:{state:'pending'}}};
 const trialState=(device,integrated)=>vm.runInContext(`snapshot=${JSON.stringify({device,integrated})};render()`,trialContext);
 trialState({state:'recovery',serial:'A'});
 assert.equal(trial('componentPackage').disabled,false);
 assert.equal(trial('componentDownload').hidden,true);
 trialState(device,prepared);
 assert.equal(trial('componentAdvancedReview').hidden,true);
 assert.equal(trial('componentDownloadBackup').disabled,false);
 assert.equal(trial('componentInstallFactory').disabled,false);
 const installed={...prepared,steps:{...prepared.steps,application:{state:'verifying'}}};
 trialState({state:'recovery',serial:'A'},installed);
 assert.equal(trial('componentInstallFactory').hidden,true);
 assert.equal(trial('componentRestoreFactory').hidden,true);
 assert.equal(trial('componentRestoreApex').hidden,false);
 assert.equal(trial('componentRestoreApex').disabled,false);
 assert.equal(trial('componentPackage').disabled,true,'Keep the checkpoint until rollback');
 const available={device:{state:'recovery',serial:'A'},preview:true,
  release:{version:'0.1.0-beta.1',prerelease:true},trial_offer:{revision:'0123456789abcdef',version:'0.1.0-beta.1'}};
 vm.runInContext(`snapshot=${JSON.stringify(available)};render()`,trialContext);
 assert.equal(trial('betaChoice').hidden,false);
 assert.match(trial('betaPublic').textContent,/ApexTX v1.*0\.1\.0-beta\.1/);
 assert.match(trial('betaTrial').textContent,/ApexTX v2.*01234567/);
 assert.equal(trial('bundledTrialPrepare').disabled,false);
 await trial('bundledTrialPrepare').onclick();
 assert.equal(calls.at(-1).url,'/api/components/prepare-trial');
 assert.deepEqual(JSON.parse(calls.at(-1).options.body),{serial:'A',revision:'0123456789abcdef'});
 vm.runInContext('running=false;requesting=false;render()',trialContext);
 trial('preview').checked=false;
 await trial('preview').onchange();
 assert.equal(trial('betaChoice').hidden,true);
 assert.equal(vm.runInContext('mode',trialContext),'update');
 console.log('Shared flasher UI: connection states, all languages, offline/manual, version policy, busy guards, and explicit upgrade request passed.');
})().catch(error=>{console.error(error);process.exitCode=1;});
