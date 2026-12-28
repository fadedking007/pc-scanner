-- PC Scanner dashboard for BeamNG.drive
--
-- Sends short text messages to PC Scanner on this same PC (127.0.0.1, port 4444): speed, revs and
-- the rest of the dashboard about 40 times a second, and warning lights, broken parts, the car's
-- name, resets and jumps about 10 times a second. No game settings are needed.
-- It only reads values. It never changes anything about the car or the game.

local M = {}

local udp
local timer, driveTimer = 0, 0
local resets = 0
local jump, bestJump = 0, 0
local hit, calm, lastDamage, hurt = 0, 1.5, 0, 9 -- crashes, see feelCrash
local parts = {} -- broken things that don't have a fixed name
local failed = false

-- Each code is on if any of its parts are damaged. The order must match the Flipper app.
local codes = {
  {"engineDisabled", "engineLockedUp", "engineHydrolocked", "catastrophicOverrevDamage", "catastrophicOverTorqueDamage", "blockMelted", "cylinderWallsMelted"},
  {"coolantOverheating"},
  {"oilOverheating"},
  {"radiatorLeak"},
  {"oilpanLeak", "oilRadiatorLeak"},
  {"oilLevelCritical", "starvedOfOil"},
  {"headGasketDamaged"},
  {"pistonRingsDamaged"},
  {"rodBearingsDamaged"},
  {"mildOverrevDamage", "mildOverTorqueDamage", "impactDamage", "engineReducedTorque"},
  {"inductionSystemDamaged", "turbochargerDamaged"},
  {"exhaustBroken"},
  {"engineIsHydrolocking"}
}
local partCodes = {"powertrain", "fuel", "tire", "wheel", "brake"} -- the codes after those

-- Newer versions of the game keep names in a language file, so the cars it comes with are listed here
local cars = {
  atv = "FPU Wydra", autobello = "Autobello Piccolina", barstow = "Gavril Barstow", bastion = "Bruckell Bastion",
  bluebuck = "Gavril Bluebuck", bolide = "Civetta Bolide", burnside = "Burnside Special", bx = "Ibishu BX-Series",
  citybus = "Wentward DT40L", covet = "Ibishu Covet", etk800 = "ETK 800-Series", etkc = "ETK K-Series",
  etki = "ETK I-Series", fullsize = "Gavril Grand Marshal", hopper = "Ibishu Hopper", lansdale = "Soliad Lansdale",
  legran = "Bruckell LeGran", md_series = "Gavril MD-Series", midsize = "Ibishu Pessima", midtruck = "Autobello Stambecco",
  miramar = "Ibishu Miramar", moonhawk = "Bruckell Moonhawk", nine = "Bruckell Nine", pessima = "Ibishu Pessima",
  pickup = "Gavril D-Series", pigeon = "Ibishu Pigeon", racetruck = "SP Dunekicker", roamer = "Gavril Roamer",
  rockbouncer = "SP Rockbasher", sbr = "Hirochi SBR4", scintilla = "Civetta Scintilla", sunburst2 = "Hirochi Sunburst",
  us_semi = "Gavril T-Series", utv = "Hirochi Aurata", van = "Gavril H-Series", vivace = "Cherrier Vivace",
  wendover = "Soliad Wendover", wigeon = "Ibishu Wigeon", wl40 = "Hirochi WL-40"
}

-- The first real name in there. Things like "vehiclesData.covet.Name" are places in the language file.
local function findText(x, depth)
  if type(x) == "string" then
    if x ~= "" and not (x:find("^[%w_]+%.[%w_%.]+$")) then return x end
  elseif type(x) == "table" and depth < 3 then
    for _, inside in pairs(x) do
      local text = findText(inside, depth + 1)
      if text then return text end
    end
  end
end

local carName
local function getName()
  if carName then return carName end
  local folder = tostring(v.vehicleDirectory or vehiclePath or ""):match("vehicles/([^/]+)")
  local name = folder and cars[folder] or findText(v.data.information and v.data.information.name, 0)
  if not name and folder then
    name = folder:gsub("_", " "):gsub("(%a)([%w]*)", function(first, rest) return first:upper() .. rest end)
  end
  carName = (name or "Car"):gsub("[^%w%.%-%(%)' ]", " ")
  return carName
end

local function on(x)
  return x ~= nil and x ~= false and x ~= 0
end

local function onDamage(data)
  parts = {}
  for _, broken in pairs(data.powertrain or {}) do
    if broken == true then parts.powertrain = true end
  end
  for _, broken in pairs(data.energyStorage or {}) do
    if broken == true then parts.fuel = true end
  end
  for name, broken in pairs(data.wheels or {}) do
    if broken == true then
      if name:find("^tire") then parts.tire = true
      elseif name:find("^brakeOverHeat") then -- hot, not broken
      elseif name:find("^brake") then parts.brake = true
      else parts.wheel = true end
    end
  end
end

local function updateJump(dt)
  local count = wheels.wheelCount or 0
  local flying = count > 0 and obj:getGroundSpeed() > 6
  for i = 0, count - 1 do
    if not flying then break end
    local w = wheels.wheels[i]
    flying = w ~= nil and w.contactMaterialID1 == -1 and w.contactMaterialID2 == -1
  end
  if flying then
    jump = jump + dt
  else
    if jump > bestJump then bestJump = jump end
    jump = 0
  end
end

-- A crash is a sudden spike in the g-forces. Corners and braking build up slowly, so the smoothed
-- numbers keep up with them and there's no difference to see. New damage makes it more certain.
local function feelCrash(dt)
  local damage = beamstate.damage or 0
  hurt = damage > lastDamage + 50 and 0 or hurt + dt
  lastDamage = damage
  calm = math.max(0, calm - dt)
  if calm > 0 then return end -- being placed on the road isn't a crash
  local x, y, z = sensors.gx - sensors.gx2, sensors.gy - sensors.gy2, sensors.gz - sensors.gz2
  local spike = math.sqrt(x * x + y * y + z * z) / 9.81
  if spike ~= spike then return end
  if spike > (hurt < 0.25 and 2 or 5) then hit = math.max(hit, math.min(spike, 99)) end
end

local function whole(x, scale)
  x = tonumber(x) or 0
  if x ~= x or x > 1e6 or x < -1e6 then x = 0 end
  return math.floor(x * scale + 0.5)
end

local function send()
  local e = electrics.values
  local faults, engine = 0, on(e.checkengine)
  for i, names in ipairs(codes) do
    for _, name in ipairs(names) do
      if damageTracker.getDamage("engine", name) == true then
        faults = faults + 2 ^ (i - 1)
        engine = true
        break
      end
    end
  end
  for i, name in ipairs(partCodes) do
    if parts[name] then faults = faults + 2 ^ (#codes + i - 1) end
  end
  if parts.powertrain or parts.fuel then engine = true end
  local lights = (engine and 1 or 0) + (on(e.lowfuel) and 2 or 0) + ((on(e.lowpressure) or parts.tire) and 4 or 0)
  local metric = (settings.getValue("uiUnitLength") or "metric") == "metric"
  udp:sendto(string.format("PCSCANNER|2|%s|%s|%d|%d|%d|%d|%d|%d|%d", tostring(objectId), getName(), lights, faults,
    math.floor(beamstate.damage or 0), resets, metric and 1 or 0, math.floor(bestJump * 1000), math.max(0, whole(e.maxrpm, 1))), "127.0.0.1", 4444)
end

local function sendDrive()
  local e = electrics.values
  -- The same light numbers as OutGauge
  local lights = (on(e.shouldShift) and 1 or 0) + (on(e.highbeam) and 2 or 0) + (on(e.parkingbrake) and 4 or 0)
    + ((on(e.hasESC) and (on(e.esc) or on(e.tcs))) and 16 or 0)
    + (on(e.signal_L) and 32 or 0) + (on(e.signal_R) and 64 or 0) + (on(e.oil) and 256 or 0)
    + (e.engineRunning == 0 and 512 or 0) + ((on(e.hasABS) and on(e.absActive)) and 1024 or 0)
  udp:sendto(string.format("PCSCANDRIVE|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d",
    math.max(0, whole(e.gearIndex, 1) + 1), math.abs(whole(e.wheelspeed or e.airspeed, 100)), math.max(0, whole(e.rpm, 1)),
    whole(e.turboBoost, 100 / 14.504), whole(e.watertemp, 1), whole(e.fuel, 100), whole(e.oiltemp, 1), lights,
    whole(e.throttle, 100), whole(e.brake, 100), whole(e.clutch, 100),
    -- g-forces in 1/100 g: to the left, forward, up, and the crash since the last message
    whole(sensors.gx2, 100 / 9.81), whole(-sensors.gy2, 100 / 9.81), whole(sensors.gz2 - obj:getGravity(), 100 / 9.81), whole(hit, 100)), "127.0.0.1", 4444)
  hit = 0
end

local function step(dt)
  updateJump(dt)
  feelCrash(dt)
  local real = obj:getRealdt()
  driveTimer = driveTimer + real
  if driveTimer >= 0.024 then
    driveTimer = 0
    sendDrive()
  end
  timer = timer + real
  if timer < 0.1 then return end
  timer = 0
  send()
end

local function updateGFX(dt)
  if failed or not udp or not playerInfo.firstPlayerSeated then return end
  -- If anything goes wrong, stop quietly instead of bothering the game
  local ok, problem = pcall(step, dt)
  if not ok then
    failed = true
    log("W", "pcScannerDash", "stopped: " .. tostring(problem))
  end
end

local function onReset()
  resets = resets + 1
  parts = {}
  jump = 0
  hit, calm, lastDamage, hurt = 0, 1.5, 0, 9
end

local function onExtensionLoaded()
  udp = socket.udp()
  damageTracker.registerDamageUpdateCallback(onDamage)
end

local function onExtensionUnloaded()
  if udp then udp:close() end
  udp = nil
end

M.updateGFX = updateGFX
M.onReset = onReset
M.onExtensionLoaded = onExtensionLoaded
M.onExtensionUnloaded = onExtensionUnloaded

return M
