scriptname TTON_OStimIntegration

string Function BoolToJson(bool val) global
    if(val)
        return "1"
    endif
    return "0"
EndFunction

string Function SanitizeRagJsonField(string val) global
    if(val == "")
        return ""
    endif
    if(StringUtil.Find(val, "\"") != -1)
        val = PapyrusUtil.StringJoin(StringUtil.Split(val, "\""), "")
    endif
    if(StringUtil.Find(val, "\\") != -1)
        val = PapyrusUtil.StringJoin(StringUtil.Split(val, "\\"), "")
    endif
    string cr = StringUtil.AsChar(13)
    if(StringUtil.Find(val, cr) != -1)
        val = PapyrusUtil.StringJoin(StringUtil.Split(val, cr), " ")
    endif
    if(StringUtil.Find(val, "\n") != -1)
        val = PapyrusUtil.StringJoin(StringUtil.Split(val, "\n"), " ")
    endif
    return val
EndFunction

bool Function IsOStimGlobalEnabled(int localFormID, bool defaultVal = true) global
    GlobalVariable g = Game.GetFormFromFile(localFormID, "OStim.esp") as GlobalVariable
    if(!g)
        return defaultVal
    endif
    return g.GetValue() != 0.0
EndFunction

bool Function IsMaleRoleFemalePair(Actor[] sortedActors) global
    if(!sortedActors || sortedActors.Length != 2 || !sortedActors[0] || !sortedActors[1])
        return false
    endif
    if(sortedActors[1].GetActorBase().GetSex() != 1 || OActorUtil.HasSchlong(sortedActors[1]))
        return false
    endif
    if(!OActorUtil.HasSchlong(sortedActors[0]))
        return false
    endif
    if(sortedActors[0].GetActorBase().GetSex() == 0)
        return true
    endif
    bool customGenitalSex = (Game.GetModByName("Schlongs of Skyrim.esp") != 255 && IsOStimGlobalEnabled(0xE04, true)) || (Game.GetModByName("TheNewGentleman.esp") != 255 && IsOStimGlobalEnabled(0xECC, true))
    return customGenitalSex && IsOStimGlobalEnabled(0xE48, true)
EndFunction

string Function BuildRagParamsJson(string mode, string furn, bool forceFurn, string activity, string intent, bool alreadySorted, bool isStart, bool isGroupJoin, int threadID, string danceType = "", int biterFormId = 0, int targetFormId = 0) global
    return "{\"mode\":\"" + SanitizeRagJsonField(mode) + "\",\"furniture\":\"" + SanitizeRagJsonField(furn) + "\",\"forceFurn\":" + BoolToJson(forceFurn) + ",\"activity\":\"" + SanitizeRagJsonField(activity) + "\",\"intent\":\"" + SanitizeRagJsonField(intent) + "\",\"danceType\":\"" + SanitizeRagJsonField(danceType) + "\",\"biterFormId\":" + biterFormId + ",\"targetFormId\":" + targetFormId + ",\"alreadySorted\":" + BoolToJson(alreadySorted) + ",\"isStart\":" + BoolToJson(isStart) + ",\"isGroupJoin\":" + BoolToJson(isGroupJoin) + ",\"threadID\":" + threadID + "}"
EndFunction

; Starts a new OStim sexual scene using RAG scene search
; @returns Thread ID of the new scene, or -1 if failed
int function StartOstimSex(Actor[] dom = none, Actor[] sub = none, string intent = "", Actor[] initiator = none, string reasoning = "", string undressMode = "", bool allowFloorFallback = true) global
    Actor player = TTON_JData.GetPlayer()
    Actor[] actors = PapyrusUtil.MergeActorArray(dom, sub, true)
    if(!actors || actors.Length == 0)
        TTON_Debug.warn("StartOstim: no valid actors provided. Aborting.")
        return -1
    endif
    actors = OActorUtil.Sort(actors, OActorUtil.EmptyArray())
    bool someActorsBusy = false
    int i = 0
    bool hasPlayer = false
    ObjectReference furn = none
    Cell firstActorCell = actors[0].GetParentCell()
    while(i < actors.Length)
        Actor current = actors[i]
        if(current == player)
            hasPlayer = true
        endif
        if(TTON_Utils.IsActorBusyWithScenes(current, false))
            someActorsBusy = true
        endif

        if(i != 0)
            Cell currenActorCell = current.GetParentCell()
            if (currenActorCell != firstActorCell)
                TTON_Utils.SetActorsPending(actors, false)
                TTON_Utils.FreeParticipants(actors)
                TTON_Debug.warn("StartOstim: actors are not in the same location. Aborting.")
                TTON_Debug.warn("StartOstim: " + TTON_Utils.GetActorName(actors[0]) + " is in " + firstActorCell + ", " + TTON_Utils.GetActorName(current) + " is in " + currenActorCell)
                return -1
            endif
        endif

        Form actorFurniture = StorageUtil.GetFormValue(current, "TTON_FurnitureActor")

        if(actorFurniture)
            furn = actorFurniture as ObjectReference
            StorageUtil.UnsetFormValue(current, "TTON_FurnitureActor")
        endif
        i += 1
    endwhile
    if(someActorsBusy)
        TTON_Utils.SetActorsPending(actors, false)
        TTON_Utils.FreeParticipants(actors)
        TTON_Debug.warn("StartOstim: tried to start new thread with actors who are busy in another thread.")
        return -1
    endif

    if(furn)
        TTON_Debug.debug("StartOstim: waiting for actors to be near furniture before starting scene. Furniture: " + furn)
        int stucktimer = 0
        int startGen = OStimNet.GetLocationGeneration()
        bool waitingForArrival = true
        while (waitingForArrival && stucktimer <= 10)
            Actor farthestTarget = none
            float farthestDist = 0.0
            int wIdx = 0
            while (wIdx < actors.Length)
                Actor candidate = actors[wIdx]
                if (candidate && candidate != player)
                    float d = candidate.GetDistance(furn)
                    if (d > 160.0 && d > farthestDist)
                        farthestTarget = candidate
                        farthestDist = d
                    endif
                endif
                wIdx += 1
            endwhile
            if (!farthestTarget)
                waitingForArrival = false
            else
                if (startGen != OStimNet.GetLocationGeneration())
                    TTON_Debug.info("Player moved to another location while waiting for actors to reach furniture. Canceling scene.")
                    StorageUtil.FormListRemove(none, "TTON_FurnitureList", furn)
                    TTON_Utils.SetActorsPending(actors, false)
                    TTON_Utils.FreeParticipants(actors)
                    return -1
                endif
                TTON_Debug.debug("StartOstim: actor " + farthestTarget + " is not near furniture yet. Distance: " + farthestDist + ". Waiting...")
                stucktimer += 1
                Utility.Wait(5.0)
            endif
        endwhile
        TTON_Debug.debug("Finished waiting for actors to be near furniture. Stucktimer: " + stucktimer)
    endif

    TTON_Debug.info("StartOstim: Starting sexual scene with actors: " + actors + ", intent: " + intent)
    Actor leadActor = none
    if(initiator && initiator.Length > 0 && initiator[0])
        leadActor = initiator[0]
    elseif(dom && dom.Length > 0)
        leadActor = dom[0]
    endif
    string newScene = ""
    bool canUseDefaultUndress = undressMode == "true" && IsMaleRoleFemalePair(actors) && OStimNavigator.IsSceneLoaded("OStim2PStandingApartMF")
    int ragStartGen = OStimNet.GetLocationGeneration()

    if(!furn && canUseDefaultUndress)
        TTON_Debug.debug("StartOstim: Skipping scene search for undressing with 2 MF actors. Using default undressing scene.")
        newScene = "OStim2PStandingApartMF"
    elseif(furn)
        string furnType = OFurniture.GetFurnitureType(furn)
        string furnParams = BuildRagParamsJson("sex", furnType, true, "", intent, true, true, false, -1)
        newScene = OStimNet.SearchSceneRAG(actors, dom, leadActor, furnParams, reasoning)
        if(newScene == "")
            if(!allowFloorFallback)
                TTON_Debug.warn("StartOstim: No compatible scene found on furniture " + furn + " (type=" + furnType + ") and floor fallback is disabled. Aborting scene start.")
                StorageUtil.FormListRemove(none, "TTON_FurnitureList", furn)
                TTON_Utils.SetActorsPending(actors, false)
                TTON_Utils.FreeParticipants(actors)
                return -1
            endif
            TTON_Debug.warn("StartOstim: No compatible scene found on furniture " + furn + " (type=" + furnType + "). Falling back to floor.")
            StorageUtil.FormListRemove(none, "TTON_FurnitureList", furn)
            furn = none
            if(canUseDefaultUndress)
                newScene = "OStim2PStandingApartMF"
            else
                string floorFallbackParams = BuildRagParamsJson("sex", "", false, "", intent, true, true, false, -1)
                newScene = OStimNet.SearchSceneRAG(actors, dom, leadActor, floorFallbackParams, reasoning)
            endif
        endif
    else
        string floorParams = BuildRagParamsJson("sex", "", false, "", intent, true, true, false, -1)
        newScene = OStimNet.SearchSceneRAG(actors, dom, leadActor, floorParams, reasoning)
    endif

    if(ragStartGen != OStimNet.GetLocationGeneration())
        TTON_Debug.info("StartOstim: Player moved to another location during scene search. Canceling scene.")
        if(furn)
            StorageUtil.FormListRemove(none, "TTON_FurnitureList", furn)
        endif
        TTON_Utils.SetActorsPending(actors, false)
        TTON_Utils.FreeParticipants(actors)
        return -1
    endif

    if(newScene == "")
        if(furn)
            StorageUtil.FormListRemove(none, "TTON_FurnitureList", furn)
        endif
        TTON_Debug.err("StartOstim: No compatible starting animation found for actors: " + actors + " (intent=" + intent + "). Aborting scene start.")
        Debug.Notification("OStimNet: No compatible animations found for these participants.")
        TTON_Utils.SetActorsPending(actors, false)
        TTON_Utils.FreeParticipants(actors)
        return -1
    endif

    int builderID = OThreadBuilder.create(actors)
    if(furn)
        OThreadBuilder.SetFurniture(builderID, furn)
        StorageUtil.FormListRemove(none, "TTON_FurnitureList", furn)
    else
        OThreadBuilder.NoFurniture(builderID)
    endif

    OThreadBuilder.SetStartingAnimation(builderID, newScene)
    bool isLlmSceneAdvance = SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.gameMaster.scheduledEvalNpcThreads", true)
    if(!hasPlayer && isLlmSceneAdvance)
        OThreadBuilder.NoAutoMode(builderID)
    endif
    int claimToken = OStimNet.ClaimThread(intent, true, dom, sub)
    int newThreadID = OThreadBuilder.Start(builderID)
    if(!furn && newScene == "OStim2PStandingApartMF" && newThreadID != -1)
        StorageUtil.IntListAdd(none, "TTONUndressing_PendingStart", newThreadID, false)
    endif
    OStimNet.ConfirmThread(claimToken, newThreadID)
    TTON_Utils.SetActorsPending(actors, false)
    TTON_Utils.FreeParticipants(actors)

    return newThreadID
endfunction

int Function StartOStimCaring(Actor initiator, Actor participant, string actions = "", string intent = "", Actor mainActor = none, Actor secondaryActor = none, string reasoning = "") global
    Actor player = TTON_JData.GetPlayer()
    if(!initiator || !participant)
        TTON_Debug.warn("StartOStimCaring: invalid actors provided.")
        if(initiator)
            Actor[] initArr = new Actor[1]
            initArr[0] = initiator
            TTON_Utils.SetActorsPending(initArr, false)
        endif
        if(participant)
            Actor[] partArr = new Actor[1]
            partArr[0] = participant
            TTON_Utils.SetActorsPending(partArr, false)
        endif
        return -1
    endif

    Actor[] actors = OActorUtil.ToArray(initiator, participant)
    if(initiator.GetParentCell() != participant.GetParentCell())
        TTON_Debug.warn("StartOStimCaring: actors are not in the same location. Aborting.")
        TTON_Debug.warn("StartOStimCaring: " + TTON_Utils.GetActorName(initiator) + " is in " + initiator.GetParentCell() + ", " + TTON_Utils.GetActorName(participant) + " is in " + participant.GetParentCell())
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif
    bool someActorsBusy = TTON_Utils.IsActorBusyWithScenes(initiator, false) || TTON_Utils.IsActorBusyWithScenes(participant, false)
    if(someActorsBusy)
        TTON_Debug.warn("StartOstim: tried to start new thread with actors who are busy in another thread.")
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif

    actors = OActorUtil.Sort(actors, OActorUtil.EmptyArray())

    TTON_Debug.info("StartOstim: Starting non-sexual scene with actors: " + actors + ", actions: " + actions)
    Actor effectiveMain = initiator
    Actor effectiveSecondary = participant
    if(mainActor && secondaryActor)
        effectiveMain = mainActor
        effectiveSecondary = secondaryActor
    endif
    Actor[] careMain = OActorUtil.ToArray(effectiveMain)
    Actor[] careSecondary = OActorUtil.ToArray(effectiveSecondary)

    int ragStartGen = OStimNet.GetLocationGeneration()
    string careParams = BuildRagParamsJson("care", "", false, actions, intent, true, true, false, -1)
    string newScene = OStimNet.SearchSceneRAG(actors, careMain, initiator, careParams, reasoning)
    if(ragStartGen != OStimNet.GetLocationGeneration())
        TTON_Debug.info("StartOStimCaring: Player moved to another location during scene search. Canceling scene.")
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif
    if(newScene == "")
        TTON_Debug.err("StartOStimCaring: No compatible care animation found for actors: " + actors + " (intent=" + intent + ", actions=" + actions + "). Aborting scene start.")
        Debug.Notification("OStimNet: No compatible care animations found for these participants.")
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif

    int builderID = OThreadBuilder.create(actors)
    OThreadBuilder.NoFurniture(builderID)
    OThreadBuilder.SetDuration(builderID, SkyrimNetApi.GetConfigInt("Plugin_OStimNet", "tton.settings.nonSexualDuration", 20) as float)
    OThreadBuilder.NoAutoMode(builderID)
    OThreadBuilder.NoPlayerControl(builderID)

    OThreadBuilder.SetStartingAnimation(builderID, newScene)
    int claimToken = OStimNet.ClaimThreadWithType(intent, "care", careMain, careSecondary)
    int newThreadID = OThreadBuilder.Start(builderID)
    OStimNet.ConfirmThread(claimToken, newThreadID)
    TTON_Utils.SetActorsPending(actors, false)

    return newThreadID
EndFunction

; Starts a new OStim dancing thread (1-2 actors: solo or partner) using RAG scene search in "dance" mode.
; @returns Thread ID of the new scene, or -1 if failed
int Function StartOStimDancing(Actor[] mainActors, Actor[] secondaryActors = none, string intent = "platonic", Actor initiator = none, string reasoning = "", string danceType = "") global
    Actor[] actors = PapyrusUtil.MergeActorArray(mainActors, secondaryActors, true)
    if(!actors || actors.Length == 0)
        TTON_Debug.warn("StartOStimDancing: no valid actors provided. Aborting.")
        return -1
    endif
    if(actors.Length > 2)
        TTON_Debug.warn("StartOStimDancing: dances are limited to 1-2 actors (got " + actors.Length + "). Aborting.")
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif

    Cell firstActorCell = actors[0].GetParentCell()
    bool someActorsBusy = false
    int i = 0
    while(i < actors.Length)
        Actor current = actors[i]
        if(TTON_Utils.IsActorBusyWithScenes(current, false))
            someActorsBusy = true
        endif
        if(i != 0 && current.GetParentCell() != firstActorCell)
            TTON_Debug.warn("StartOStimDancing: actors are not in the same location. Aborting.")
            TTON_Utils.SetActorsPending(actors, false)
            return -1
        endif
        i += 1
    endwhile
    if(someActorsBusy)
        TTON_Debug.warn("StartOStimDancing: one or more actors are already busy in another thread.")
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif

    actors = OActorUtil.Sort(actors, OActorUtil.EmptyArray())
    if(intent == "")
        intent = "platonic"
    endif

    Actor leadActor = initiator
    if(!leadActor && mainActors && mainActors.Length > 0)
        leadActor = mainActors[0]
    endif
    if(!leadActor)
        leadActor = actors[0]
    endif

    TTON_Debug.info("StartOStimDancing: Starting dance scene with actors: " + actors + ", intent: " + intent + ", danceType: " + danceType)
    int ragStartGen = OStimNet.GetLocationGeneration()
    string danceParams = BuildRagParamsJson("dance", "", false, "dancing", intent, true, true, false, -1, danceType)
    string newScene = OStimNet.SearchSceneRAG(actors, mainActors, leadActor, danceParams, reasoning)
    if(ragStartGen != OStimNet.GetLocationGeneration())
        TTON_Debug.info("StartOStimDancing: Player moved to another location during dance search. Canceling.")
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif
    if(newScene == "")
        TTON_Debug.err("StartOStimDancing: No compatible dance animation found for actors: " + actors + " (intent=" + intent + "). Aborting.")
        Debug.Notification("OStimNet: No compatible dance animations found for these participants.")
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif

    int builderID = OThreadBuilder.create(actors)
    OThreadBuilder.NoFurniture(builderID)
    OThreadBuilder.NoAutoMode(builderID)
    if(SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.dance.noUndressing", true))
        OThreadBuilder.NoUndressing(builderID)
    endif
    bool hasPlayer = (PapyrusUtil.CountActor(actors, TTON_JData.GetPlayer()) > 0)
    int danceDur = 0
    if(hasPlayer)
        danceDur = SkyrimNetApi.GetConfigInt("Plugin_OStimNet", "tton.settings.danceDuration", 0)
    else
        danceDur = SkyrimNetApi.GetConfigInt("Plugin_OStimNet", "tton.dance.npcDurationSeconds", 120)
        if(danceDur < 15)
            danceDur = 15
        elseif(danceDur > 600)
            danceDur = 600
        endif
    endif
    if(danceDur > 0)
        OThreadBuilder.SetDuration(builderID, danceDur as float)
    endif

    OThreadBuilder.SetStartingAnimation(builderID, newScene)
    int claimToken = OStimNet.ClaimThreadWithType(intent, "dance", mainActors, secondaryActors)
    int newThreadID = OThreadBuilder.Start(builderID)
    OStimNet.ConfirmThread(claimToken, newThreadID)
    TTON_Utils.SetActorsPending(actors, false)

    return newThreadID
EndFunction

; Starts a new non-sexual OStim vampire bite / feeding thread (2 actors) using RAG scene search in "vampire_bite_nonsexual" mode.
; @returns Thread ID of the new scene, or -1 if failed
int Function StartOStimVampireBite(Actor[] mainActors, Actor[] secondaryActors = none, Actor biter = none, string intent = "lustful", Actor initiator = none, string reasoning = "") global
    Actor[] rawActors = PapyrusUtil.MergeActorArray(mainActors, secondaryActors, true)
    if(!rawActors || rawActors.Length != 2 || !rawActors[0] || !rawActors[1])
        TTON_Debug.warn("StartOStimVampireBite: vampire bite start requires 2 valid actors.")
        if(rawActors && rawActors.Length > 0)
            TTON_Utils.SetActorsPending(rawActors, false)
        endif
        return -1
    endif

    if(rawActors[0].GetParentCell() != rawActors[1].GetParentCell())
        TTON_Debug.warn("StartOStimVampireBite: actors are not in the same location. Aborting.")
        TTON_Utils.SetActorsPending(rawActors, false)
        return -1
    endif

    if(TTON_Utils.IsActorBusyWithScenes(rawActors[0], false) || TTON_Utils.IsActorBusyWithScenes(rawActors[1], false))
        TTON_Debug.warn("StartOStimVampireBite: one or more actors are already busy in another thread.")
        TTON_Utils.SetActorsPending(rawActors, false)
        return -1
    endif

    if(!OStimNet.CanActorsVampireBite(rawActors, -1))
        TTON_Debug.warn("StartOStimVampireBite: no compatible non-sexual vampire bite animations installed for " + rawActors)
        Debug.Notification("OStimNet: No compatible vampire bite animations found for these participants.")
        TTON_Utils.SetActorsPending(rawActors, false)
        return -1
    endif

    if(intent == "")
        intent = "lustful"
    endif

    Actor leadActor = initiator
    if(!leadActor && mainActors && mainActors.Length > 0 && mainActors[0])
        leadActor = mainActors[0]
    endif
    if(!leadActor)
        leadActor = rawActors[0]
    endif

    Actor effectiveBiter = OStimNet.ResolveVampireBiter(rawActors, biter, leadActor)
    if(!effectiveBiter)
        TTON_Debug.warn("StartOStimVampireBite: neither participant qualifies as a vampire biter.")
        TTON_Utils.SetActorsPending(rawActors, false)
        return -1
    endif

    Actor otherActor = rawActors[0]
    if(otherActor == effectiveBiter)
        otherActor = rawActors[1]
    endif

    ; Place effectiveBiter first before OActorUtil.Sort so same-penis pairs default to [biter, target].
    Actor[] actors = OActorUtil.Sort(OActorUtil.ToArray(effectiveBiter, otherActor), OActorUtil.EmptyArray())

    Actor[] effectiveMain = mainActors
    Actor[] effectiveSecondary = secondaryActors
    if(!effectiveMain || effectiveMain.Length == 0)
        effectiveMain = OActorUtil.ToArray(leadActor)
        effectiveSecondary = PapyrusUtil.RemoveActor(actors, leadActor)
    elseif(!effectiveSecondary || effectiveSecondary.Length == 0)
        effectiveSecondary = PapyrusUtil.GetDiffActor(actors, effectiveMain, false, false)
    endif

    int biterFid = effectiveBiter.GetFormID()
    int targetFid = otherActor.GetFormID()
    TTON_Debug.info("StartOStimVampireBite: Starting vampire bite scene with actors: " + actors + ", biter: " + effectiveBiter + ", target: " + otherActor + ", intent: " + intent)
    int ragStartGen = OStimNet.GetLocationGeneration()
    string biteParams = BuildRagParamsJson("vampire_bite_nonsexual", "", false, "vampirebiting", intent, true, true, false, -1, "", biterFid, targetFid)
    string newScene = OStimNet.SearchSceneRAG(actors, effectiveMain, leadActor, biteParams, reasoning)
    if(newScene == "" && ragStartGen == OStimNet.GetLocationGeneration())
        Actor[] reversedActors = OActorUtil.Sort(OActorUtil.ToArray(otherActor, effectiveBiter), OActorUtil.EmptyArray())
        if(reversedActors.Length == 2 && reversedActors[0] != actors[0])
            newScene = OStimNet.SearchSceneRAG(reversedActors, effectiveMain, leadActor, biteParams, reasoning)
            if(newScene != "")
                actors = reversedActors
            endif
        endif
    endif

    if(ragStartGen != OStimNet.GetLocationGeneration())
        TTON_Debug.info("StartOStimVampireBite: Player moved to another location during scene search. Canceling.")
        TTON_Utils.SetActorsPending(rawActors, false)
        return -1
    endif
    if(newScene == "")
        TTON_Debug.err("StartOStimVampireBite: No compatible vampire bite animation found for actors: " + actors + " (intent=" + intent + "). Aborting.")
        Debug.Notification("OStimNet: No compatible vampire bite animations found for these participants.")
        TTON_Utils.SetActorsPending(rawActors, false)
        return -1
    endif

    int builderID = OThreadBuilder.create(actors)
    OThreadBuilder.NoFurniture(builderID)
    OThreadBuilder.SetDuration(builderID, SkyrimNetApi.GetConfigInt("Plugin_OStimNet", "tton.settings.nonSexualDuration", 20) as float)
    OThreadBuilder.NoAutoMode(builderID)
    OThreadBuilder.NoPlayerControl(builderID)

    OThreadBuilder.SetStartingAnimation(builderID, newScene)
    int claimToken = OStimNet.ClaimThreadWithType(intent, "care", effectiveMain, effectiveSecondary)
    int newThreadID = OThreadBuilder.Start(builderID)
    OStimNet.ConfirmThread(claimToken, newThreadID)
    TTON_Utils.SetActorsPending(rawActors, false)

    return newThreadID
EndFunction

; Escalates an active Care or Dance thread into a Sexual encounter.
; - Dance threads with unchanged actors and no furniture move escalate seamlessly in-place.
; - Care threads (which have fixed OStim stopTimer / NoPlayerControl) or furniture moves
;   pre-resolve the sexual scene and restart cleanly via continuation override so the
;   encounter timeline and spectators are preserved without a premature stop event.
int Function EscalateThreadToSex(int oldThreadID, Actor[] main, Actor[] secondary, string intent, string furn = "", string reason = "", string undressMode = "") global
    Actor player = TTON_JData.GetPlayer()
    Actor[] actors = PapyrusUtil.MergeActorArray(main, secondary, true)
    if(!actors || actors.Length == 0)
        TTON_Debug.warn("EscalateThreadToSex: no valid actors provided.")
        return -1
    endif

    ; If the original Care/Dance thread ended while LLM evaluation ran, start a fresh sexual scene seamlessly.
    if(oldThreadID == -1 || !OThread.IsRunning(oldThreadID))
        TTON_Debug.info("EscalateThreadToSex: previous thread " + oldThreadID + " already ended; starting sexual scene directly.")
        if(furn != "" && furn != "floor")
            ObjectReference lateFurn = FindSuitableFurniture(main[0], furn)
            if(lateFurn)
                TTON_Utils.MakeParticipantsWalkToFurniture(actors, lateFurn)
            endif
        endif
        return StartOstimSex(main, secondary, intent, none, reason, undressMode)
    endif

    string oldType = OStimNet.GetThreadType(oldThreadID)
    if(oldType == "sexual")
        TTON_Debug.info("EscalateThreadToSex: thread " + oldThreadID + " is already sexual; shifting intent instead.")
        TTON_Utils.SetActorsPending(actors, false)
        OStimChangeIntent(actors[0], intent, main, reason)
        return oldThreadID
    endif

    Actor[] currentActors = OThread.GetActors(oldThreadID)
    bool sameActors = (currentActors.Length == actors.Length)
    if(sameActors)
        int idx = 0
        while(idx < actors.Length)
            if(PapyrusUtil.CountActor(currentActors, actors[idx]) == 0)
                sameActors = false
            endif
            idx += 1
        endwhile
    endif

    string curFurnType = OThread.GetFurnitureType(oldThreadID)
    if(curFurnType == "none" || curFurnType == "floor")
        curFurnType = ""
    endif
    bool wantsFurnitureRelocation = (furn != "" && furn != "floor" && furn != curFurnType)

    bool hasPlayer = (PapyrusUtil.CountActor(actors, player) > 0)
    bool undressEnabled = SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.undress.enableUndressingNpc", true)
    if(hasPlayer)
        undressEnabled = SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.undress.enableUndressingPlayer", true)
    endif

    Actor[] sortedActors = OActorUtil.Sort(actors, OActorUtil.EmptyArray())
    bool canUseDefaultUndress = undressEnabled && undressMode == "true" && IsMaleRoleFemalePair(sortedActors) && OStimNavigator.IsSceneLoaded("OStim2PStandingApartMF")
    Actor leadActor = none
    if(main && main.Length > 0)
        leadActor = main[0]
    else
        leadActor = sortedActors[0]
    endif

    ; Path A: In-place escalation for Dance threads ONLY when actors and furniture stay the same
    ; AND the dance thread has neither NoUndressing nor a stopTimer baked into OStim.
    ; Otherwise fall through to Path C (fast continuation restart) so the escalated Sexual thread
    ; starts fresh without NO_UNDRESSING or any leftover dance timer (player: no timer; NPC-NPC: default OStim sex settings).
    bool danceBlocksUndress = SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.dance.noUndressing", true)
    bool danceHasTimer = (!hasPlayer) || (SkyrimNetApi.GetConfigInt("Plugin_OStimNet", "tton.settings.danceDuration", 0) > 0)
    if(oldType == "dance" && !danceBlocksUndress && !danceHasTimer && sameActors && !wantsFurnitureRelocation)
        TTON_Debug.info("EscalateThreadToSex: escalating Dance thread " + oldThreadID + " in-place to Sexual (intent=" + intent + ")")
        int ragStartGen = OStimNet.GetLocationGeneration()
        string nextScene = ""
        bool doSmartUndress = (curFurnType == "" && undressEnabled && undressMode == "true" && IsMaleRoleFemalePair(currentActors) && OStimNavigator.IsSceneLoaded("OStim2PStandingApartMF"))
        if(!doSmartUndress)
            string sexParams = BuildRagParamsJson("sex", curFurnType, curFurnType != "", "", intent, true, true, false, oldThreadID)
            nextScene = OStimNet.SearchSceneRAG(currentActors, main, leadActor, sexParams, reason)
        endif
        if(ragStartGen != OStimNet.GetLocationGeneration())
            TTON_Utils.SetActorsPending(actors, false)
            return -1
        endif
        if(!OThread.IsRunning(oldThreadID))
            return StartOstimSex(main, secondary, intent, none, reason, undressMode)
        endif
        if(!doSmartUndress && nextScene == "")
            TTON_Debug.warn("EscalateThreadToSex: no compatible sexual scene found for in-place escalation on thread " + oldThreadID)
            Debug.Notification("OStimNet: No compatible sexual animations found to escalate this scene.")
            TTON_Utils.SetActorsPending(actors, false)
            return -1
        endif

        OStimNet.EscalateThreadToSexual(oldThreadID, intent, main, secondary)
        TTON_Utils.SetActorsPending(actors, false)

        if(doSmartUndress)
            StorageUtil.IntListAdd(none, "TTONUndressing_ActiveThreads", oldThreadID, false)
            StorageUtil.IntListRemove(none, "TTONUndressing_InterruptedThreads", oldThreadID, true)
            OThread.WarpTo(oldThreadID, "OStim2PStandingApartMF", 5)
            TTON_Undress.SmartUndress(oldThreadID, currentActors)
        else
            OThread.WarpTo(oldThreadID, nextScene, 5)
        endif
        return oldThreadID
    endif

    ; Path B: Furniture relocation requested — find furniture first; if found, stop old thread, walk, and start sex.
    if(wantsFurnitureRelocation)
        ObjectReference targetFurn = FindSuitableFurniture(main[0], furn)
        if(targetFurn)
            TTON_Debug.info("EscalateThreadToSex: relocating thread " + oldThreadID + " to furniture " + targetFurn + " for sexual escalation.")
            if(OThread.IsRunning(oldThreadID))
                OThread.Stop(oldThreadID)
                int w = 0
                while(OThread.IsRunning(oldThreadID) && w < 20)
                    Utility.Wait(0.1)
                    w += 1
                endwhile
                Utility.Wait(0.2)
            endif
            TTON_Utils.MakeParticipantsWalkToFurniture(actors, targetFurn)
            return StartOstimSex(main, secondary, intent, none, reason, undressMode)
        endif
        ; No matching furniture nearby — fall through to on-the-spot floor continuation below.
    endif

    ; Path C: On-the-spot continuation restart (Care -> Sexual, or Dance with adjusted actors).
    ; Resolve the sexual scene BEFORE stopping the old thread so stop->start completes in < 1s
    ; inside OStimNet's 5s continuation grace window, preserving timeline & spectators cleanly.
    int ragGen = OStimNet.GetLocationGeneration()
    string newScene = ""
    if(canUseDefaultUndress)
        newScene = "OStim2PStandingApartMF"
    else
        string floorParams = BuildRagParamsJson("sex", "", false, "", intent, true, true, false, -1)
        newScene = OStimNet.SearchSceneRAG(sortedActors, main, leadActor, floorParams, reason)
    endif
    if(ragGen != OStimNet.GetLocationGeneration())
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif
    if(newScene == "")
        TTON_Debug.err("EscalateThreadToSex: no compatible sexual scene found for escalation restart.")
        Debug.Notification("OStimNet: No compatible sexual animations found to escalate this scene.")
        TTON_Utils.SetActorsPending(actors, false)
        return -1
    endif

    if(OThread.IsRunning(oldThreadID))
        OStimNet.SetContinuationOverrideWithType(oldThreadID, intent, "sexual", main, secondary)
        OStimNet.SetThreadContinuation(oldThreadID, true)
        OThread.Stop(oldThreadID)
        int waitSteps = 0
        while(OThread.IsRunning(oldThreadID) && waitSteps < 20)
            Utility.Wait(0.1)
            waitSteps += 1
        endwhile
        Utility.Wait(0.2)
    endif

    int builderID = OThreadBuilder.create(sortedActors)
    OThreadBuilder.NoFurniture(builderID)
    OThreadBuilder.SetStartingAnimation(builderID, newScene)
    bool isLlmSceneAdvance = SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.gameMaster.scheduledEvalNpcThreads", true)
    if(!hasPlayer && isLlmSceneAdvance)
        OThreadBuilder.NoAutoMode(builderID)
    endif
    int claimToken = OStimNet.ClaimThreadWithType(intent, "sexual", main, secondary)
    int newThreadID = OThreadBuilder.Start(builderID)
    if(newScene == "OStim2PStandingApartMF" && newThreadID != -1)
        StorageUtil.IntListAdd(none, "TTONUndressing_PendingStart", newThreadID, false)
    endif
    OStimNet.ConfirmThread(claimToken, newThreadID)
    TTON_Utils.SetActorsPending(actors, false)
    TTON_Utils.FreeParticipants(actors)
    return newThreadID
EndFunction

; Stops ongoing OStim thread
; @param actors Array of actors to include in the scene
; @returns Thread ID of the new scene, or -1 if failed
Function StopOStim(Actor initiator) global
    int ThreadId = OActor.GetSceneID(initiator)
    OThread.Stop(ThreadId)
EndFunction

; Changes the intent of an ongoing OStim thread, reshuffles actor roles, and warps
; the scene to one appropriate for the new intent.
; @param akActor       Any actor currently participating in the thread
; @param newIntent     The new intent string (e.g. "dom", "lustful", "romantic")
; @param newMainActors Actors to assign as the primary role for the new intent.
;                      Remaining thread participants become secondary automatically.
Function OStimChangeIntent(Actor akActor, string newIntent, Actor[] newMainActors, string reasoning = "") global
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1)
        TTON_Debug.warn("OStimChangeIntent: actor " + akActor + " is not in any active thread.")
        return
    endif
    Actor requestor = akActor
    if(newMainActors && newMainActors.Length > 0 && newMainActors[0] && OActor.GetSceneID(newMainActors[0]) == ThreadID)
        requestor = newMainActors[0]
    endif
    OStimNet.SetThreadIntent(ThreadID, newIntent, newMainActors)
    OStimChangeScene(akActor, newIntent, requestor, reasoning)
EndFunction

; Searches for a target animation scene for an ongoing OStim thread via RAG without warping.
string Function SearchOStimSceneChange(Actor akActor, string intent, Actor requestor = none, string reasoning = "", string danceType = "", Actor[] mainActorsOverride = none) global
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID))
        return ""
    endif
    string furn = OThread.GetFurnitureType(ThreadID)
    if(furn == "none" || furn == "floor")
        furn = ""
    endif
    bool forceFurn = true

    Actor[] actors = OThread.GetActors(ThreadID)
    if(intent == "")
        intent = OStimNet.GetThreadIntent(ThreadID)
    endif
    Actor[] mainActors = mainActorsOverride
    if(!mainActors || mainActors.Length == 0)
        mainActors = OStimNet.GetMainActors(ThreadID)
    endif
    Actor effectiveRequestor = requestor
    if(!effectiveRequestor)
        effectiveRequestor = akActor
    endif
    string threadType = OStimNet.GetThreadType(ThreadID)
    string ragMode = "sex"
    string ragActivity = ""
    if(threadType == "dance")
        ragMode = "dance"
        ragActivity = "dancing"
    endif
    string changeParams = BuildRagParamsJson(ragMode, furn, forceFurn, ragActivity, intent, true, false, false, ThreadID, danceType)
    return OStimNet.SearchSceneRAG(actors, mainActors, effectiveRequestor, changeParams, reasoning)
EndFunction

; Searches for a compatible vampire bite scene for an ongoing OStim thread (sexual or non-sexual) via RAG without warping.
string Function SearchOStimVampireBiteChange(Actor akActor, Actor biter = none, Actor target = none, Actor requestor = none, string reasoning = "") global
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID))
        return ""
    endif
    string furn = OThread.GetFurnitureType(ThreadID)
    if(furn == "none" || furn == "floor")
        furn = ""
    endif

    Actor[] actors = OThread.GetActors(ThreadID)
    string intent = OStimNet.GetThreadIntent(ThreadID)
    Actor[] mainActors = OStimNet.GetMainActors(ThreadID)
    Actor effectiveRequestor = requestor
    if(!effectiveRequestor)
        effectiveRequestor = akActor
    endif
    Actor effectiveBiter = OStimNet.ResolveVampireBiter(actors, biter, effectiveRequestor)
    int biterFid = 0
    if(effectiveBiter)
        biterFid = effectiveBiter.GetFormID()
    endif
    int targetFid = 0
    if(target && target != effectiveBiter && OActor.GetSceneID(target) == ThreadID)
        targetFid = target.GetFormID()
    endif

    string threadType = OStimNet.GetThreadType(ThreadID)
    string ragMode = "vampire_bite_nonsexual"
    if(threadType == "sexual")
        ragMode = "vampire_bite_sexual"
    endif
    string changeParams = BuildRagParamsJson(ragMode, furn, true, "vampirebiting", intent, true, false, false, ThreadID, "", biterFid, targetFid)
    return OStimNet.SearchSceneRAG(actors, mainActors, effectiveRequestor, changeParams, reasoning)
EndFunction

; Transitions an ongoing Dance thread into a non-sexual Vampire Bite Care thread via continuation
; restart so nonSexualDuration stopTimer and head/face stripping apply cleanly while preserving timeline.
int Function TransitionDanceToVampireBite(int oldThreadID, string targetSceneId) global
    if(oldThreadID == -1 || targetSceneId == "" || !OThread.IsRunning(oldThreadID))
        return -1
    endif
    Actor[] currentActors = OThread.GetActors(oldThreadID)
    if(!currentActors || currentActors.Length < 2)
        return -1
    endif

    string intent = OStimNet.GetThreadIntent(oldThreadID)
    if(intent == "")
        intent = "lustful"
    endif
    Actor[] main = OStimNet.GetMainActors(oldThreadID)
    Actor[] secondary = OStimNet.GetSecondaryActors(oldThreadID)
    if(!main || main.Length == 0)
        main = OActorUtil.ToArray(currentActors[0])
        secondary = PapyrusUtil.RemoveActor(currentActors, currentActors[0])
    elseif(!secondary || secondary.Length == 0)
        secondary = PapyrusUtil.GetDiffActor(currentActors, main, false, false)
    endif
    ObjectReference furnRef = OThread.GetFurniture(oldThreadID)

    OStimNet.SetContinuationOverrideWithType(oldThreadID, intent, "care", main, secondary)
    OStimNet.SetThreadContinuation(oldThreadID, true)
    OThread.Stop(oldThreadID)
    int waitSteps = 0
    Utility.Wait(0.1)
    while(OThread.IsRunning(oldThreadID) && waitSteps < 20)
        Utility.Wait(0.1)
        waitSteps += 1
    endwhile
    Utility.Wait(0.2)

    int builderID = OThreadBuilder.create(currentActors)
    if(furnRef)
        OThreadBuilder.SetFurniture(builderID, furnRef)
    else
        OThreadBuilder.NoFurniture(builderID)
    endif
    OThreadBuilder.SetDuration(builderID, SkyrimNetApi.GetConfigInt("Plugin_OStimNet", "tton.settings.nonSexualDuration", 20) as float)
    OThreadBuilder.NoAutoMode(builderID)
    OThreadBuilder.NoPlayerControl(builderID)
    OThreadBuilder.SetStartingAnimation(builderID, targetSceneId)

    int claimToken = OStimNet.ClaimThreadWithType(intent, "care", main, secondary)
    int newThreadID = OThreadBuilder.Start(builderID)
    OStimNet.ConfirmThread(claimToken, newThreadID)
    return newThreadID
EndFunction

; Changes the animation scene of an ongoing OStim scene via RAG
Function OStimChangeScene(Actor akActor, string intent, Actor requestor = none, string reasoning = "", string danceType = "") global
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID))
        return
    endif
    string sceneId = SearchOStimSceneChange(akActor, intent, requestor, reasoning, danceType)
    if(!OThread.IsRunning(ThreadID))
        return
    endif
    if(sceneId != "")
        OThread.WarpTo(ThreadID, sceneId, 5)
    endif
EndFunction

; Changes the animation speed of an ongoing OStim scene
; @param ThreadId The ID of the thread to modify
; @param speed Direction to change speed ("increase" or "decrease")
Function OStimChangeSpeed(int ThreadId, string speed) global
    int currentSpeed = OThread.GetSpeed(ThreadId)
    string sceneId = OThread.GetScene(ThreadId)
    int maxSpeed = OMetadata.GetMaxSpeed(sceneId)
    int minSpeed = OMetadata.GetDefaultSpeed(sceneId)
    if(speed == "increase" && currentSpeed < maxSpeed)
        currentSpeed += 1
    elseif(speed == "decrease" && currentSpeed > minSpeed)
        currentSpeed -= 1
    endif
    OThread.SetSpeed(ThreadId, currentSpeed)
EndFunction

; Adds new actors to an ongoing OStim scene
; @param ThreadID The ID of the thread to modify
; @param newActors Array of actors to add to the scene
; @param newIntent The new intent string for the thread
; @param main LLM-evaluated main actors for the new thread (optional, actor-add path)
; @param secondary LLM-evaluated secondary actors for the new thread (optional, actor-add path)
function AddActorsToActiveThread(int ThreadID, actor[] newActors, string newIntent, Actor[] main = none, Actor[] secondary = none, Actor requestor = none, string reasoning = "") global
    if(!newActors || newActors.Length == 0)
        TTON_Debug.warn("AddActorsToActiveThread: no actors provided for thread " + ThreadID + ".")
        return
    endif
    if(!OThread.IsRunning(ThreadID))
        TTON_Utils.SetActorsPending(newActors, false)
        return
    endif
    Actor[] currentActors = OThread.GetActors(ThreadID)
    Actor[] filteredActors = PapyrusUtil.RemoveActor(PapyrusUtil.GetDiffActor(newActors, currentActors, false, false), none)
    if(filteredActors.Length == 0)
        TTON_Utils.SetActorsPending(newActors, false)
        TTON_Debug.warn("AddActorsToActiveThread: all candidate actors are already in thread " + ThreadID + ".")
        return
    endif

    Actor[] combinedActors = PapyrusUtil.MergeActorArray(currentActors, filteredActors, true)
    string migFurn = OThread.GetFurnitureType(ThreadID)
    if(migFurn == "none" || migFurn == "floor" || (migFurn != "" && !OFurniture.IsChildOf("bed", migFurn)))
        migFurn = ""
    endif
    Actor effectiveRequestor = requestor
    if(!effectiveRequestor && filteredActors.Length > 0)
        effectiveRequestor = filteredActors[0]
    endif
    string threadType = OStimNet.GetThreadType(ThreadID)
    string ragMode = "sex"
    string ragActivity = ""
    if(threadType == "dance")
        ragMode = "dance"
        ragActivity = "dancing"
    endif
    string joinParams = BuildRagParamsJson(ragMode, migFurn, false, ragActivity, newIntent, false, false, true, ThreadID)
    string startingScene = OStimNet.SearchSceneRAG(combinedActors, main, effectiveRequestor, joinParams, reasoning)
    TTON_Utils.SetActorsPending(newActors, false)
    if(!OThread.IsRunning(ThreadID))
        TTON_Debug.info("AddActorsToActiveThread: thread " + ThreadID + " ended while resolving group scene.")
        return
    endif

    OStimNet.SetContinuationOverrideWithType(ThreadID, newIntent, threadType, main, secondary)
    OStimNet.SetThreadContinuation(ThreadID, true)
    int newThreadID = -1
    if(startingScene != "")
        newThreadID = OStimHotSwap.AddActorsToThreadEx(ThreadID, filteredActors, startingScene)
    else
        newThreadID = OStimHotSwap.AddActorsToThread(ThreadID, filteredActors)
    endif
    if(newThreadID == -1)
        OStimNet.SetThreadContinuation(ThreadID, false)
        TTON_Debug.warn("AddActorsToActiveThread: OStimHotSwap failed to add actors to thread " + ThreadID + "; cleared continuation state.")
    endif
endfunction

ObjectReference Function ScanBestBeds(ObjectReference centerRef, float radius = 1200.0) global
    ; clean up deprecated StorageUtil sotrages
    StorageUtil.ClearFormListPrefix("TTON_DoubleBeds")
    StorageUtil.ClearFormListPrefix("TTON_SingleBeds")
    StorageUtil.ClearFormListPrefix("TTON_Bedrolls")
    StorageUtil.ClearFormListPrefix("TTON_OtherBeds")

    ObjectReference doublebed = OFurniture.FindFurnitureOfType("doublebed", centerRef, radius)
    if(doublebed)
        return doublebed
    endif


    ObjectReference singlebed = OFurniture.FindFurnitureOfType("singlebed", centerRef, radius)
    if(singlebed)
        return singlebed
    endif
    ObjectReference bedroll = OFurniture.FindFurnitureOfType("bedroll", centerRef, radius)
    if(bedroll)
        return bedroll
    endif

    return none
EndFunction

ObjectReference Function FindSuitableFurniture(Actor akActor, string furnitureType, float radius = 1200.0) global
    ObjectReference finalFurniture = none

    if(furnitureType && furnitureType == "floor")
        finalFurniture = none
    elseif(furnitureType && furnitureType != "bed")
        finalFurniture = OFurniture.FindFurnitureOfType(furnitureType, akActor, radius)
    else
        finalFurniture = TTON_OStimIntegration.ScanBestBeds(akActor, radius)
    endif

    if(finalFurniture)
        TTON_Debug.debug("Found furniture for OStim scene: " + finalFurniture)
        Storageutil.FormListAdd(none, "TTON_FurnitureList", finalFurniture)
        StorageUtil.SetFormValue(akActor, "TTON_FurnitureActor", finalFurniture)
        return finalFurniture
    endif

    return none
EndFunction
