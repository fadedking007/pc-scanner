-- PC Scanner dashboard for BeamNG.drive
--
-- Sends short text messages to PC Scanner on this same PC (127.0.0.1, port 4444): speed, revs and
-- the rest of the dashboard about 40 times a second, and warning lights, broken parts, the car's
-- name, resets and jumps about 10 times a second. It also sends the roads around the car and the speed limit. No game settings are needed.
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

-- ---------- the mini map ----------
-- The game's own road map (the one traffic uses) is turned into short straight lines once. After that
-- the ones around the car are sent every time it has gone 100 meters.

local roads -- all lines in the level: x1, y1, x2, y2, width
local grid = {} -- which lines are in each square of 100 by 100 meters
local builder -- does the work a bit at a time, so the game doesn't stutter
local mapTimer, mapWait, mapSet, mapAnchor, mapAge, mapFailed = 0, 2, 0, nil, 0, false
local CELL, REACH, MOST, EACH = 100, 500, 192, 16

local function addRoad(a, b, width)
  local n = #roads + 1
  roads[n] = {a.x, a.y, b.x, b.y, width}
  local x1, x2 = math.floor(math.min(a.x, b.x) / CELL), math.floor(math.max(a.x, b.x) / CELL)
  local y1, y2 = math.floor(math.min(a.y, b.y) / CELL), math.floor(math.max(a.y, b.y) / CELL)
  if (x2 - x1 + 1) * (y2 - y1 + 1) > 400 then return end
  for x = x1, x2 do
    for y = y1, y2 do
      local key = x * 65536 + y
      local list = grid[key]
      if not list then list = {} grid[key] = list end
      list[#list + 1] = n
    end
  end
end

-- Leaves out points that make less than 2 meters of difference
local function straighten(points, from, to, width)
  local a, b = points[from], points[to]
  local dx, dy = b.x - a.x, b.y - a.y
  local len = math.sqrt(dx * dx + dy * dy)
  local worst, at = 2, nil
  for i = from + 1, to - 1 do
    local px, py = points[i].x - a.x, points[i].y - a.y
    local off = len > 0.1 and math.abs(px * dy - py * dx) / len or math.sqrt(px * px + py * py)
    if off > worst then worst, at = off, i end
  end
  if at then
    straighten(points, from, at, width)
    straighten(points, at, to, width)
  elseif len > 0.5 then
    addRoad(a, b, width)
  end
end

local function buildRoads(data)
  local graph, places, sizes = data.graph, data.positions, data.radius
  local links, done, count = {}, {}, 0
  local function rest()
    count = count + 1
    if count % 400 == 0 then coroutine.yield() end
  end
  -- Some links are only listed on one side
  for a, others in pairs(graph) do
    for b in pairs(others) do
      if places[a] and places[b] and a ~= b then
        links[a] = links[a] or {}
        links[b] = links[b] or {}
        links[a][b] = true
        links[b][a] = true
      end
    end
    rest()
  end
  local function key(a, b)
    a, b = tostring(a), tostring(b)
    return a < b and a .. "/" .. b or b .. "/" .. a
  end
  -- Where a road goes on after a point: the only other way, or straight across a junction
  local function onward(last, here)
    local n, other = 0, nil
    for c in pairs(links[here]) do
      n = n + 1
      if c ~= last then other = c end
    end
    if n == 2 then return other end
    local a, b = places[last], places[here]
    local dx, dy = b.x - a.x, b.y - a.y
    local best, go = 0.99, nil
    for c in pairs(links[here]) do
      local ex, ey = places[c].x - b.x, places[c].y - b.y
      local size = math.sqrt((dx * dx + dy * dy) * (ex * ex + ey * ey))
      if c ~= last and size > 0 and (dx * ex + dy * ey) / size > best then
        best, go = (dx * ex + dy * ey) / size, c
      end
    end
    return go
  end
  local function follow(a, b)
    if done[key(a, b)] then return end
    local points, width = {places[a]}, 0
    local last, here = a, b
    while true do
      done[key(last, here)] = true
      points[#points + 1] = places[here]
      width = math.max(width, (sizes[here] or 2) * 2)
      rest()
      if #points > 60 then break end
      local after = onward(last, here)
      if not after or done[key(here, after)] then break end
      last, here = here, after
    end
    straighten(points, 1, #points, width)
  end
  for a, others in pairs(links) do
    for b in pairs(others) do
      -- Only from the ends of a road
      if not onward(b, a) then follow(a, b) end
    end
    rest()
  end
  -- What's left goes around in circles, or was too long for one go
  for a, others in pairs(links) do
    for b in pairs(others) do follow(a, b) end
  end
end

-- 0 to 4095 in two letters. Uses none of the characters that mean something in a message.
local function pair(n)
  n = math.max(0, math.min(4095, math.floor(n + 0.5)))
  return string.char(48 + math.floor(n / 64), 48 + n % 64)
end

local function sendRoads(px, py)
  local ax, ay = math.floor(px + 0.5), math.floor(py + 0.5)
  local near, seen = {}, {}
  for x = math.floor((ax - REACH) / CELL), math.floor((ax + REACH) / CELL) do
    for y = math.floor((ay - REACH) / CELL), math.floor((ay + REACH) / CELL) do
      for _, n in ipairs(grid[x * 65536 + y] or {}) do
        if not seen[n] then
          seen[n] = true
          local r = roads[n]
          -- Cut off what's outside of the square that fits in a message
          local x1, y1, x2, y2 = r[1] - ax, r[2] - ay, r[3] - ax, r[4] - ay
          local from, to = 0, 1
          for _, e in ipairs({{x1, x2 - x1}, {y1, y2 - y1}}) do
            if math.abs(e[2]) < 1e-6 then
              if math.abs(e[1]) > 511 then from = 2 end
            else
              local p, q = (-511 - e[1]) / e[2], (511 - e[1]) / e[2]
              from, to = math.max(from, math.min(p, q)), math.min(to, math.max(p, q))
            end
          end
          if from < to then
            local dx, dy = x2 - x1, y2 - y1
            local part = math.max(from, math.min(to, -(x1 * dx + y1 * dy) / (dx * dx + dy * dy)))
            local nx, ny = x1 + part * dx, y1 + part * dy
            near[#near + 1] = {nx * nx + ny * ny, pair((x1 + from * dx + 512) * 4) .. pair((y1 + from * dy + 512) * 4)
              .. pair((x1 + to * dx + 512) * 4) .. pair((y1 + to * dy + 512) * 4) .. string.char(48 + math.max(1, math.min(63, math.floor(r[5] + 0.5))))}
          end
        end
      end
    end
  end
  -- In a big city the farthest ones don't fit
  table.sort(near, function(a, b) return a[1] < b[1] end)
  local total = math.min(#near, MOST)
  local parts = math.max(1, math.ceil(total / EACH))
  for part = 1, parts do
    local text = {}
    for i = (part - 1) * EACH + 1, math.min(part * EACH, total) do text[#text + 1] = near[i][2] end
    udp:sendto(string.format("PCSCANROAD|%d|%d|%d|%d|%d|%s", mapSet, part, parts, ax, ay, table.concat(text)), "127.0.0.1", 4444)
  end
end

-- The speed limit of the road the car is on, the same one that traffic goes by
local limitTimer, limitFailed = 0, false
local function sendLimit()
  local data, limit = mapmgr.mapData, 0
  if not data then return end
  local a, b, off = mapmgr.findBestRoad(obj:getPosition(), obj:getDirectionVector())
  if a and b and off <= math.max(data.radius[a] or 0, data.radius[b] or 0) + 2 then
    local link = data.graph[a] and data.graph[a][b] or data.graph[b] and data.graph[b][a]
    limit = tonumber(link and link.speedLimit) or 0
    if limit ~= limit or limit < 1 or limit > 150 then limit = 0 end
  end
  udp:sendto(string.format("PCSCANLIMIT|%d", math.floor(limit * 100 + 0.5)), "127.0.0.1", 4444)
end

local function updateMap(dt)
  mapTimer = mapTimer + dt
  if builder then
    local ok, problem = coroutine.resume(builder)
    if not ok then error(problem) end
    if coroutine.status(builder) == "dead" then builder = nil end
    return
  end
  if not roads then
    if mapmgr.mapData then
      roads = {}
      builder = coroutine.create(buildRoads)
      coroutine.resume(builder, mapmgr.mapData)
    elseif mapTimer > mapWait then
      mapTimer, mapWait = 0, 15
      mapmgr.requestMap()
    end
    return
  end
  mapAge = mapAge + dt
  local p = obj:getPosition()
  local far = not mapAnchor or (p.x - mapAnchor[1]) ^ 2 + (p.y - mapAnchor[2]) ^ 2 > 10000
  -- Now and then it's repeated, in case PC Scanner was started later
  if far or mapAge > 5 then
    if far then mapSet, mapAnchor = mapSet % 99 + 1, {p.x, p.y} end
    mapAge = 0
    sendRoads(mapAnchor[1], mapAnchor[2])
  end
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
  local place, way = obj:getPosition(), obj:getDirectionVector()
  udp:sendto(string.format("PCSCANDRIVE|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d",
    math.max(0, whole(e.gearIndex, 1) + 1), math.abs(whole(e.wheelspeed or e.airspeed, 100)), math.max(0, whole(e.rpm, 1)),
    whole(e.turboBoost, 100 / 14.504), whole(e.watertemp, 1), whole(e.fuel, 100), whole(e.oiltemp, 1), lights,
    whole(e.throttle, 100), whole(e.brake, 100), whole(e.clutch, 100),
    -- g-forces in 1/100 g: to the left, forward, up, and the crash since the last message
    whole(sensors.gx2, 100 / 9.81), whole(-sensors.gy2, 100 / 9.81), whole(sensors.gz2 - obj:getGravity(), 100 / 9.81), whole(hit, 100),
    -- where the car is in 1/4 meters, and which way it points in 1/10 degrees from north
    whole(place.x, 4), whole(place.y, 4), whole(math.deg(math.atan2(way.x, way.y)) % 360, 10) % 3600), "127.0.0.1", 4444)
  hit = 0
end

local function step(dt)
  updateJump(dt)
  feelCrash(dt)
  local real = obj:getRealdt()
  driveTimer = driveTimer + real
  if not mapFailed then
    -- Without a map the rest still works
    local ok, problem = pcall(updateMap, real)
    if not ok then
      mapFailed = true
      log("W", "pcScannerDash", "no mini map: " .. tostring(problem))
    end
  end
  limitTimer = limitTimer + real
  if limitTimer > 0.4 and not limitFailed then
    limitTimer = 0
    local ok, problem = pcall(sendLimit)
    if not ok then
      limitFailed = true
      log("W", "pcScannerDash", "no speed limits: " .. tostring(problem))
    end
  end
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
