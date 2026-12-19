-- FTLDroid touch helper (Hyperspace Lua).
--
-- On a touch screen a right-click needs a long press, which makes moving crew
-- slow. With "Tap a room to move selected crew" on, the launcher marks every
-- finger tap with a private key (F15) just before the click. A marked tap on a
-- room, while crew are selected and nothing else wants the click, orders the
-- selected crew there: the first to the square that was tapped (if free), the
-- rest to the room's free squares. Every other tap (a crew member, a door, a
-- button, aiming a weapon or system, any open window) is left alone, and so are
-- mouse clicks and drags, which are never marked.
--
-- Hyperspace's Lua can't send a right-click (CApp's input methods aren't
-- bound), so the order is given with CrewMember:MoveToRoom, as Hyperspace's
-- own tile-based crew movement does.

local TAP_KEY = Defines.SDL.KEY_F15
local TILE = 35           -- FTL room grid size, in pixels
local DEBUG = false       -- log each decision to FTL_HS.log

local function dbg(...)
    if DEBUG then log("FTLDroid touch: " .. table.concat({...}, " ")) end
end

local tapMarked = false   -- the next left press came from a finger tap
local swallowUp = false   -- that press became a move order; drop its release

-- The ship and room under a tap, in that ship's coordinates, or nil.
local function roomUnderTap(gui, cc, x, y)
    local player = Hyperspace.ships.player
    if player then
        local p = cc.worldCurrentMouse
        local room = player.ship:GetSelectedRoomId(p.x, p.y, true)
        if room >= 0 then return player, room, p.x, p.y end
    end
    -- the enemy ship, for our own boarders standing on it
    local enemy = Hyperspace.ships.enemy
    if enemy and gui.combatControl.open then
        local cbc = gui.combatControl
        local wx = x - cbc.position.x - cbc.targetPosition.x
        local wy = y - cbc.position.y - cbc.targetPosition.y
        local room = enemy.ship:GetSelectedRoomId(wx, wy, true)
        if room >= 0 then return enemy, room, wx, wy end
    end
    return nil
end

-- What a marked tap at (x, y) should do: nil to leave it alone, or the ship,
-- room and tap position to move the selected crew to.
local function moveTarget(x, y)
    local app = Hyperspace.App
    if app.menu.bOpen then return nil end
    local world = app.world
    if not world or not world.bStartedGame then return nil end
    local gui = app.gui
    if gui.menu_pause or gui.event_pause or gui.choiceBoxOpen then return nil end
    if world.starMap.bOpen then return nil end

    -- aiming something (weapon, drone, teleporter, mind control, hacking) or selling
    local mouse = Hyperspace.Mouse
    if mouse.aiming_required ~= 0 or mouse.iTeleporting ~= 0 or mouse.iMindControlling ~= 0
            or mouse.iHacking ~= 0 or mouse.bSellingStuff then
        return nil
    end
    if gui.combatControl.weapControl.armedWeapon then return nil end

    local cc = gui.crewControl
    if cc.selectedCrew:size() == 0 then return nil end
    if cc.potentialSelectedCrew:size() > 0 then return nil end   -- finger is on a crew member
    if cc.selectedDoor then return nil end                      -- finger is on a door

    -- Crew control only tracks the mouse while no window (upgrades, store,
    -- crew list) covers the ship; if it missed this position, leave the tap be.
    if cc.currentMouse.x ~= x or cc.currentMouse.y ~= y then return nil end

    return roomUnderTap(gui, cc, x, y)
end

local function slotOccupied(ship, room, slot, intruder)
    for i = 0, ship.vCrewList:size() - 1 do
        local c = ship.vCrewList[i]
        if c.currentSlot.roomId == room and c.currentSlot.slotId == slot
                and c.intruder == intruder then
            return true
        end
    end
    return false
end

-- Orders the selected crew on `ship` into `room`; returns how many moved.
local function moveSelectedCrew(ship, room, wx, wy)
    local cc = Hyperspace.App.gui.crewControl
    local r = ship.ship.vRoomList[room]
    local cols = math.floor(r.rect.w / TILE)
    local rows = math.floor(r.rect.h / TILE)
    local tx = math.floor((wx - r.rect.x) / TILE)
    local ty = math.floor((wy - r.rect.y) / TILE)
    local tapped = (tx >= 0 and tx < cols and ty >= 0 and ty < rows) and (tx + cols * ty) or -1

    local moved = 0
    for i = 0, cc.selectedCrew:size() - 1 do
        local crew = cc.selectedCrew[i]
        local intruder = crew.iShipId ~= ship.iShipId
        if crew.currentShipId == ship.iShipId and crew:GetControllable() and crew:Functional() then
            local slot = -1
            if moved == 0 and tapped >= 0 then
                if crew.currentSlot.roomId == room and crew.currentSlot.slotId == tapped then
                    slot = tapped   -- already there
                elseif not slotOccupied(ship, room, tapped, intruder) then
                    slot = tapped
                end
            end
            if slot < 0 then
                if crew.currentSlot.roomId == room then
                    slot = crew.currentSlot.slotId          -- already in the room: stay put
                elseif not ship.ship:FullRoom(room, intruder) then
                    slot = ship.ship:GetAvailableRoomSlot(room, intruder)
                end
            end
            dbg("crew", i, "room", crew.currentSlot.roomId, crew.currentSlot.slotId, "->", room, slot)
            if slot >= 0 and not (crew.currentSlot.roomId == room and crew.currentSlot.slotId == slot) then
                if crew:MoveToRoom(room, slot, true) then moved = moved + 1 end
            elseif slot >= 0 then
                moved = moved + 1
            end
        end
    end
    return moved
end

script.on_internal_event(Defines.InternalEvents.ON_KEY_DOWN, function(key)
    if key == TAP_KEY then
        tapMarked = true
        return Defines.Chain.PREEMPT
    end
    return Defines.Chain.CONTINUE
end)

script.on_internal_event(Defines.InternalEvents.ON_KEY_UP, function(key)
    if key == TAP_KEY then return Defines.Chain.PREEMPT end
    return Defines.Chain.CONTINUE
end)

script.on_internal_event(Defines.InternalEvents.ON_MOUSE_L_BUTTON_DOWN, function(x, y)
    if not tapMarked then return Defines.Chain.CONTINUE end
    tapMarked = false
    local ok, ship, room, wx, wy = pcall(moveTarget, x, y)
    if not ok then
        log("FTLDroid touch: " .. tostring(ship))
        return Defines.Chain.CONTINUE
    end
    dbg("tap", x, y, "room", tostring(room))
    if not ship then return Defines.Chain.CONTINUE end
    local ok2, moved = pcall(moveSelectedCrew, ship, room, wx, wy)
    if not ok2 then
        log("FTLDroid touch: " .. tostring(moved))
        return Defines.Chain.CONTINUE
    end
    dbg("moved", moved)
    swallowUp = true
    return Defines.Chain.PREEMPT
end)

script.on_internal_event(Defines.InternalEvents.ON_MOUSE_L_BUTTON_UP, function(x, y)
    if swallowUp then
        swallowUp = false
        return Defines.Chain.PREEMPT
    end
    return Defines.Chain.CONTINUE
end)
