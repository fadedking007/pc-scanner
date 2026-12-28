import os,sys
MOD=os.path.join(os.path.dirname(os.path.abspath(__file__)),'../Source/BeamNG mod/lua/vehicle/extensions/auto/pcScannerDash.lua')
import lupa
from lupa import luajit21 as lj
L=lj.LuaRuntime(); print(L.lua_implementation)
L.execute(r'''
sent={}; nowdt=0.05
socket={udp=function() return {sendto=function(s,d,ip,p) sent[#sent+1]=d.." -> "..ip..":"..p end,close=function() end} end}
dmg={engine={}}; cb=nil
damageTracker={getDamage=function(g,n) return dmg[g] and (dmg[g][n] or false) or false end,registerDamageUpdateCallback=function(f) cb=f end}
electrics={values={maxrpm=7200,gearIndex=3,wheelspeed=26.82,rpm=6512.4,turboBoost=9,watertemp=91.4,fuel=0.5,oiltemp=99,throttle=1,brake=0.25,clutch=0,signal_L=1,engineRunning=1,parkingbrake=0,highbeam=0,oil=0,checkengine=0,lowfuel=0,lowpressure=0}}; beamstate={damage=12.7}
settings={getValue=function() return "imperial" end}
objectId=1234; v={data={information={name="Ibishu Covet|X"}}}
wheels={wheelCount=4,wheels={}}; for i=0,3 do wheels.wheels[i]={contactMaterialID1=4,contactMaterialID2=-1} end
obj={getRealdt=function() return nowdt end,getGroundSpeed=function() return 20 end}
playerInfo={firstPlayerSeated=true}; logs={}; log=function(a,b,c) logs[#logs+1]=c end
''')
M=L.execute(open(MOD).read())
L.globals().M=M
r=lambda s:L.execute(s)
r('M.onExtensionLoaded(); for i=1,2 do M.updateGFX(0.05) end')
r('for i=0,3 do wheels.wheels[i].contactMaterialID1=-1 end for i=1,30 do M.updateGFX(0.05) end for i=0,3 do wheels.wheels[i].contactMaterialID1=2 end M.updateGFX(0.05) M.updateGFX(0.05)')
r('dmg.engine.radiatorLeak=true dmg.engine.headGasketDamaged=true cb({wheels={tireFL=true,brakeOverHeatFL=1,FR=true},powertrain={driveshaft=false}}) electrics.values.lowfuel=true M.updateGFX(0.05) M.updateGFX(0.05)')
r('dmg={engine={}} M.onReset() M.onReset() M.updateGFX(0.05) M.updateGFX(0.05)')
S=list(L.globals().sent.values()); D=[x for x in S if 'DRIVE' in x]; S=[x for x in S if 'DRIVE' not in x]; print(len(D),D[-1]); print(len(S)); [print(x) for x in (S[0],S[-3],S[-2],S[-1])]
r('playerInfo.firstPlayerSeated=false'); n=len(list(L.globals().sent.values())); r('for i=1,20 do M.updateGFX(0.05) end'); print('other cars quiet:',len(list(L.globals().sent.values()))==n)
r('playerInfo.firstPlayerSeated=true v=nil for i=1,9 do M.updateGFX(0.05) end'); print('fails quietly:',list(L.globals().logs.values()))

for setup in ('vehiclePath="/vehicles/covet/" v={data={information={name={"vehiclesData.covet.Name"}}}}','vehiclePath="/vehicles/bmw_m3/" v={data={information={name={a={b="BMW M3 GTR"}}}}}','vehiclePath="/vehicles/star_lander2/" v={data={information={name="vehiclesData.x.Name"}}}','v={vehicleDirectory="vehicles/zz/",data={}}','vehiclePath=nil v={data={information={name="Old Car"}}}'):
    r('sent={}; '+setup); M=L.execute(open(MOD).read()); L.globals().M=M
    r('M.onExtensionLoaded() for i=1,3 do M.updateGFX(0.05) end'); print([x.split('|')[3] for x in L.globals().sent.values() if 'NNER' in x][0])
