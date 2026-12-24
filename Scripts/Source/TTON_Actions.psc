scriptname TTON_Actions extends Quest

;==========================================================================
; Main Registration
;==========================================================================

; Registers all available OStimNet actions with the SkyrimNet system.
; This is the main entry point for registering all sex-related actions.
Function RegisterActions()
; placeholder
EndFunction

string Function SanitizeJsonString(string val)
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

; -------------------------------------------------
; Body Animation Tag
; -------------------------------------------------

string Function GetTags()
    Form cuddle = Game.GetFormFromFile(0x800, "SkyrimNet_Cuddle.esp")
    Form sexlab = Game.GetFormFromFile(0x800, "SkyrimNet_SexLab.esp")
    if(cuddle || sexlab)
        ; commenting it for now until wind's sexlab/cuddle implement tag begavior
        ; return "BodyAnimation"
        return ""
    endif
    return ""
EndFunction

;==========================================================================
; Start Care Scene Action
; This action initiates a strictly non-sexual intimacy scene focused on
; gentle interactions like kissing, hugging, or cuddling.
;==========================================================================

; Placeholder handler for initiating the care scene.
; Actual implementation should be added when the underlying scene logic is available.
Function StartCareSceneExecute(Actor akActor, Actor participant1, string activity, string intent, Actor initiator, string reasoning)
    TTON_Debug.debug("StartCareSceneExecute called with actor: " + TTON_Utils.GetActorName(akActor) + ", participant: " + TTON_Utils.GetActorName(participant1) + ", activity: " + activity + ", intent: " + intent + ", initiator: " + TTON_Utils.GetActorName(initiator) + ", reasoning: " + reasoning)
    if(TTON_Utils.IsSexLabInCharge())
        TTON_Debug.warn("OStimNet is disabled for player scenes while SkyrimNet_SexLab has control.")
        return
    endif

    if(!participant1)
        TTON_Debug.warn(TTON_Utils.GetActorName(akActor) + " wanted to start care scene but failed to get participant1.")
        return
    endif

    ; check if any of potential participants are already in other ostim threads
    if(TTON_Utils.IsActorBusyWithScenes(akActor) || TTON_Utils.IsActorBusyWithScenes(participant1))
        TTON_Debug.warn("Can't start new OStim scene one or more of potential participants is already a part of ongoing OStim/Sexlab thread.")
        return
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("StartCareScene", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action StartCareScene is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    Actor main
    Actor secondary
    if(initiator == akActor)
        main = akActor
        secondary = participant1
    else
        main = participant1
        secondary = akActor
    endif
    Actor player = TTON_JData.GetPlayer()
    Actor[] actors = OActorUtil.ToArray(main, secondary)

    TTON_Utils.SetActorsPending(actors, true)

    string json = "{ \"activity\": \"" + SanitizeJsonString(activity) + "\", \"intent\": \"" + SanitizeJsonString(intent) + "\", \"isSexual\": false, \"threadType\": \"care\" }"
    int result = OStimNet.ShowConfirmationModal("StartCareScene", OActorUtil.ToArray(main), OActorUtil.ToArray(secondary), json)
    bool earlyReturn = result == -1 || result == 1 || result == 2

    if(result == -1)
        TTON_Debug.warn("Failed to show confirmation modal for StartCareScene action.")
    endif

    if(result == 1 || result == 2)
        TTON_Debug.warn("Player declined StartCareScene action.")
    endif

    if(earlyReturn)
        TTON_Utils.SetActorsPending(actors, false)
        return
    endif

    ; When one participant is the player (confirmed via modal) and the other is the speaking NPC
    ; (who committed by triggering StartCareScene), start non-transactional scenes directly.
    ; Transactional scenes still run evaluation to assign recipient (main) vs provider (secondary) roles.
    bool isPlayerCarePair = (akActor == player || participant1 == player)
    if(isPlayerCarePair && intent != "transactional")
        TTON_OStimIntegration.StartOStimCaring(main, secondary, activity, intent, main, secondary, reasoning)
    else
        Debug.Notification("Finalizing care scene details before starting the scene...")
        string evalId = "eval_" + Utility.RandomInt(0, 999999)
        int startGen = OStimNet.GetLocationGeneration()
        StorageUtil.SetIntValue(none, "TTON_EvalGen_" + evalId, startGen)
        OStimNet.EvaluateNonSexualScene(actors, activity, intent, initiator, evalId, reasoning)
    endif
EndFunction

;==========================================================================
; Start Dance Action
; Initiates a dedicated Dance OStim thread (1-2 actors: solo or partner).
;==========================================================================

Function StartDanceActionExecute(Actor akActor, Actor participant1, string intent, Actor initiator, string reasoning, string danceType = "")
    TTON_Debug.debug("StartDanceActionExecute called with actor: " + TTON_Utils.GetActorName(akActor) + ", partner: " + TTON_Utils.GetActorName(participant1) + ", intent: " + intent + ", initiator: " + TTON_Utils.GetActorName(initiator) + ", danceType: " + danceType + ", reasoning: " + reasoning)
    if(TTON_Utils.IsSexLabInCharge())
        TTON_Debug.warn("OStimNet is disabled while SkyrimNet_SexLab has control of player scenes.")
        return
    endif
    if(!OStimNet.HasDanceScenes())
        TTON_Debug.warn("StartDanceActionExecute: no dance animations installed.")
        return
    endif

    if(akActor == participant1)
        participant1 = none
    endif

    if(TTON_Utils.IsActorBusyWithScenes(akActor) || (participant1 && TTON_Utils.IsActorBusyWithScenes(participant1)))
        TTON_Debug.warn("Can't start dance scene: one or more participants is already busy in an OStim/SexLab thread.")
        return
    endif

    Actor[] actors = OActorUtil.ToArray(akActor, participant1)

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("StartDance", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action StartDance is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    if(intent != "platonic" && intent != "romantic" && intent != "lustful" && intent != "transactional")
        intent = "platonic"
    endif

    Actor effectiveInitiator = initiator
    if(!effectiveInitiator || PapyrusUtil.CountActor(actors, effectiveInitiator) == 0)
        effectiveInitiator = akActor
    endif
    Actor[] mainActors = OActorUtil.ToArray(effectiveInitiator)
    Actor[] secondaryActors = PapyrusUtil.RemoveActor(actors, effectiveInitiator)

    TTON_Utils.SetActorsPending(actors, true)

    string safeDanceType = SanitizeJsonString(danceType)
    string json = "{ \"activity\": \"dancing\", \"intent\": \"" + SanitizeJsonString(intent) + "\", \"danceType\": \"" + safeDanceType + "\", \"isSexual\": false, \"threadType\": \"dance\" }"
    int result = OStimNet.ShowConfirmationModal("StartDance", mainActors, secondaryActors, json)
    bool earlyReturn = result == -1 || result == 1 || result == 2
    if(earlyReturn)
        TTON_Debug.warn("StartDance declined or failed modal (code=" + result + ").")
        TTON_Utils.SetActorsPending(actors, false)
        return
    endif

    Actor player = TTON_JData.GetPlayer()
    bool isPlayerDancePair = (actors.Length == 2 && (akActor == player || participant1 == player))
    ; Solo dance or 2-person player+speaker dance (both confirmed): start non-transactional dances immediately.
    if(actors.Length == 1 || (isPlayerDancePair && intent != "transactional"))
        TTON_OStimIntegration.StartOStimDancing(mainActors, secondaryActors, intent, effectiveInitiator, reasoning, danceType)
    else
        Debug.Notification("Finalizing dance scene details before starting...")
        string evalId = "eval_" + Utility.RandomInt(0, 999999)
        int startGen = OStimNet.GetLocationGeneration()
        StorageUtil.SetIntValue(none, "TTON_EvalGen_" + evalId, startGen)
        if(danceType != "")
            StorageUtil.SetStringValue(none, "TTON_EvalDanceType_" + evalId, danceType)
        endif
        OStimNet.EvaluateNonSexualScene(actors, "dancing", intent, effectiveInitiator, evalId, reasoning)
    endif
EndFunction

;==========================================================================
; Change Dance Action
; Switches the ongoing Dance OStim animation to a different dance move/style.
;==========================================================================

Function ChangeDanceActionExecute(Actor akActor, Actor initiator, string reasoning, string danceType = "")
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID))
        TTON_Debug.warn("ChangeDance action: actor is not in an active OStim thread.")
        return
    endif

    if(!initiator || OActor.GetSceneID(initiator) != ThreadID)
        initiator = akActor
    endif

    if(OStimNet.GetThreadType(ThreadID) != "dance")
        TTON_Debug.warn("ChangeDance action: thread " + ThreadID + " is not a dance thread.")
        return
    endif

    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("ChangeDance action: cannot change dance during undressing.")
        return
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("ChangeDance", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action ChangeDance is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    string safeDanceType = SanitizeJsonString(danceType)
    string proposedSceneId = TTON_OStimIntegration.SearchOStimSceneChange(akActor, OStimNet.GetThreadIntent(ThreadID), initiator, reasoning, safeDanceType)
    if(proposedSceneId == "" || !OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID || OStimNet.GetThreadType(ThreadID) != "dance")
        TTON_Debug.warn("ChangeDance action: no proposed dance found or thread ended/changed before confirmation.")
        return
    endif
    if(proposedSceneId == OThread.GetScene(ThreadID))
        TTON_Debug.debug("ChangeDance action: proposed dance matches current active scene; skipping.")
        return
    endif
    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("ChangeDance action: thread entered undressing before confirmation.")
        return
    endif

    Actor[] allActors = OThread.GetActors(ThreadID)
    Actor[] secondaryActors = PapyrusUtil.RemoveActor(allActors, akActor)
    string json = "{ \"isSexual\": false, \"threadType\": \"dance\", \"danceType\": \"" + safeDanceType + "\", \"sceneId\": \"" + SanitizeJsonString(proposedSceneId) + "\" }"
    int result = OStimNet.ShowConfirmationModal("ChangeDance", OActorUtil.ToArray(akActor), secondaryActors, json)

    if(result == -1 || result == 1 || result == 2)
        TTON_Debug.warn("ChangeDance declined or failed modal (code=" + result + ").")
        return
    endif

    if(!OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID || OStimNet.GetThreadType(ThreadID) != "dance" || OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        return
    endif

    OThread.WarpTo(ThreadID, proposedSceneId, 5)
EndFunction

;==========================================================================
; Start Vampire Bite Action
; Initiates a new non-sexual vampire bite / blood-feeding OStim scene (2 actors).
;==========================================================================

Function StartVampireBiteExecute(Actor akActor, Actor biter, Actor target, string intent, Actor initiator, string reasoning)
    TTON_Debug.debug("StartVampireBiteExecute called with actor: " + TTON_Utils.GetActorName(akActor) + ", biter: " + TTON_Utils.GetActorName(biter) + ", target: " + TTON_Utils.GetActorName(target) + ", intent: " + intent + ", initiator: " + TTON_Utils.GetActorName(initiator) + ", reasoning: " + reasoning)
    if(TTON_Utils.IsSexLabInCharge())
        TTON_Debug.warn("OStimNet is disabled while SkyrimNet_SexLab has control of player scenes.")
        return
    endif

    if(biter && target && biter != akActor && target != akActor)
        TTON_Debug.warn(TTON_Utils.GetActorName(akActor) + " tried to start a vampire bite between two other actors (" + TTON_Utils.GetActorName(biter) + " and " + TTON_Utils.GetActorName(target) + "); speaker must be either biter or target.")
        return
    endif

    Actor partner = none
    if(target && target != akActor)
        partner = target
    elseif(biter && biter != akActor)
        partner = biter
    endif

    if(!partner || partner == akActor)
        TTON_Debug.warn(TTON_Utils.GetActorName(akActor) + " wanted to start vampire bite scene but failed to resolve partner from biter/target.")
        return
    endif

    if(TTON_Utils.IsActorBusyWithScenes(akActor) || TTON_Utils.IsActorBusyWithScenes(partner))
        TTON_Debug.warn("Can't start vampire bite scene: one or more participants is already busy in an OStim/SexLab thread.")
        return
    endif

    Actor[] pairActors = OActorUtil.ToArray(akActor, partner)
    if(!OStimNet.CanActorsVampireBite(pairActors, -1))
        TTON_Debug.warn("StartVampireBiteExecute: no compatible non-sexual vampire bite scene available for " + TTON_Utils.GetActorName(akActor) + " and " + TTON_Utils.GetActorName(partner) + ".")
        return
    endif

    bool allowAgg = SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.settings.enableAggressiveIntent", false)
    if(intent == "aggressive" && !allowAgg)
        intent = "dom"
    endif
    if(intent != "platonic" && intent != "romantic" && intent != "lustful" && intent != "transactional" && intent != "dom" && intent != "aggressive")
        intent = "lustful"
    endif

    Actor effectiveInitiator = initiator
    if(!effectiveInitiator || (effectiveInitiator != akActor && effectiveInitiator != partner))
        effectiveInitiator = akActor
    endif

    Actor preferredBiter = biter
    if(!preferredBiter && target == akActor)
        preferredBiter = partner
    elseif(!preferredBiter && target == partner)
        preferredBiter = akActor
    endif

    Actor effectiveBiter = OStimNet.ResolveVampireBiter(pairActors, preferredBiter, effectiveInitiator)
    if(!effectiveBiter)
        TTON_Debug.warn("StartVampireBiteExecute: failed to resolve a qualifying vampire biter.")
        return
    endif

    Actor effectiveTarget = partner
    if(effectiveBiter == partner)
        effectiveTarget = akActor
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("StartVampireBite", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action StartVampireBite is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    Actor main
    Actor secondary
    if(effectiveInitiator == akActor)
        main = akActor
        secondary = partner
    else
        main = partner
        secondary = akActor
    endif
    Actor player = TTON_JData.GetPlayer()
    Actor[] actors = OActorUtil.ToArray(main, secondary)

    TTON_Utils.SetActorsPending(actors, true)

    string json = "{ \"activity\": \"vampirebiting\", \"intent\": \"" + SanitizeJsonString(intent) + "\", \"isSexual\": false, \"threadType\": \"care\", \"leadActorId\": " + effectiveBiter.GetFormID() + ", \"targetActorId\": " + effectiveTarget.GetFormID() + " }"
    int result = OStimNet.ShowConfirmationModal("StartVampireBite", OActorUtil.ToArray(main), OActorUtil.ToArray(secondary), json)
    bool earlyReturn = result == -1 || result == 1 || result == 2
    if(earlyReturn)
        TTON_Debug.warn("StartVampireBite declined or failed modal (code=" + result + ").")
        TTON_Utils.SetActorsPending(actors, false)
        return
    endif

    bool isPlayerBitePair = (akActor == player || partner == player)
    if(isPlayerBitePair && (intent == "platonic" || intent == "romantic" || intent == "lustful"))
        TTON_OStimIntegration.StartOStimVampireBite(OActorUtil.ToArray(main), OActorUtil.ToArray(secondary), effectiveBiter, intent, effectiveInitiator, reasoning)
    else
        Debug.Notification("Finalizing vampire bite scene details before starting...")
        string evalId = "eval_" + Utility.RandomInt(0, 999999)
        int startGen = OStimNet.GetLocationGeneration()
        StorageUtil.SetIntValue(none, "TTON_EvalGen_" + evalId, startGen)
        StorageUtil.SetFormValue(none, "TTON_EvalBiter_" + evalId, effectiveBiter)
        if(result == 5)
            StorageUtil.SetIntValue(none, "TTON_EvalSkippedAggModal_" + evalId, 1)
        endif
        OStimNet.EvaluateNonSexualScene(actors, "vampirebiting", intent, effectiveInitiator, evalId, reasoning)
    endif
EndFunction

;==========================================================================
; Change To Vampire Bite Action
; Explicitly transitions an active thread (sexual, care, or dance) to a
; compatible vampire bite scene matching the thread's sexual/non-sexual filter.
;==========================================================================

Function ChangeToVampireBiteExecute(Actor akActor, Actor biter, Actor target, Actor initiator, string reasoning)
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID))
        TTON_Debug.warn("ChangeToVampireBite action: actor is not in an active OStim thread.")
        return
    endif

    string threadType = OStimNet.GetThreadType(ThreadID)
    if(threadType != "sexual" && threadType != "care" && threadType != "dance")
        TTON_Debug.warn("ChangeToVampireBite action: unsupported thread type '" + threadType + "' on thread " + ThreadID + ".")
        return
    endif

    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("ChangeToVampireBite action: cannot change scene during undressing.")
        return
    endif

    if(!initiator || OActor.GetSceneID(initiator) != ThreadID)
        initiator = akActor
    endif

    Actor[] allActors = OThread.GetActors(ThreadID)
    if(!OStimNet.CanActorsVampireBite(allActors, ThreadID))
        TTON_Debug.warn("ChangeToVampireBite action: no compatible vampire bite scene available for thread " + ThreadID + ".")
        return
    endif

    Actor effectiveBiter = OStimNet.ResolveVampireBiter(allActors, biter, initiator)
    if(!effectiveBiter)
        TTON_Debug.warn("ChangeToVampireBite action: failed to resolve a qualifying vampire biter on thread " + ThreadID + ".")
        return
    endif

    Actor effectiveTarget = none
    if(target && target != effectiveBiter && OActor.GetSceneID(target) == ThreadID)
        effectiveTarget = target
    elseif(akActor != effectiveBiter)
        effectiveTarget = akActor
    else
        int tIdx = 0
        while(tIdx < allActors.Length && !effectiveTarget)
            if(allActors[tIdx] && allActors[tIdx] != effectiveBiter)
                effectiveTarget = allActors[tIdx]
            endif
            tIdx += 1
        endwhile
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("ChangeToVampireBite", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action ChangeToVampireBite is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    string proposedSceneId = TTON_OStimIntegration.SearchOStimVampireBiteChange(akActor, effectiveBiter, effectiveTarget, initiator, reasoning)
    if(proposedSceneId == "" || !OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID || OStimNet.GetThreadType(ThreadID) != threadType)
        TTON_Debug.warn("ChangeToVampireBite action: no proposed vampire bite scene found or thread ended/changed before confirmation.")
        return
    endif
    if(proposedSceneId == OThread.GetScene(ThreadID))
        TTON_Debug.debug("ChangeToVampireBite action: proposed vampire bite matches current active scene; skipping.")
        return
    endif
    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("ChangeToVampireBite action: thread entered undressing before confirmation.")
        return
    endif

    string isSexJson = "false"
    if(threadType == "sexual")
        isSexJson = "true"
    endif

    int targetFid = 0
    if(effectiveTarget)
        targetFid = effectiveTarget.GetFormID()
    endif

    Actor[] secondaryActors = PapyrusUtil.RemoveActor(allActors, akActor)
    string liveIntent = OStimNet.GetThreadIntent(ThreadID)
    string json = "{ \"isSexual\": " + isSexJson + ", \"threadType\": \"" + SanitizeJsonString(threadType) + "\", \"intent\": \"" + SanitizeJsonString(liveIntent) + "\", \"activity\": \"vampirebiting\", \"sceneId\": \"" + SanitizeJsonString(proposedSceneId) + "\", \"leadActorId\": " + effectiveBiter.GetFormID() + ", \"targetActorId\": " + targetFid + " }"
    int result = OStimNet.ShowConfirmationModal("ChangeToVampireBite", OActorUtil.ToArray(akActor), secondaryActors, json)
    if(result == -1 || result == 1 || result == 2)
        TTON_Debug.warn("ChangeToVampireBite declined or failed modal (code=" + result + ").")
        return
    endif

    if(!OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID || OStimNet.GetThreadType(ThreadID) != threadType || OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        return
    endif

    ; Dance threads lack Care's nonSexualDuration stopTimer and carry NO_UNDRESSING; restart seamlessly
    ; via continuation override into a Care thread so duration, slot stripping, and timeline stay intact.
    if(threadType == "dance")
        TTON_OStimIntegration.TransitionDanceToVampireBite(ThreadID, proposedSceneId)
        return
    endif

    OThread.WarpTo(ThreadID, proposedSceneId, 5)
EndFunction

;==========================================================================
; Escalate To Sex Action
; Escalates an ongoing Care or Dance thread into a Sexual encounter.
;==========================================================================

Function EscalateToSexExecute(Actor akActor, string intent, string reasoning)
    TTON_Debug.debug("EscalateToSexExecute called with actor: " + TTON_Utils.GetActorName(akActor) + ", intent: " + intent + ", reasoning: " + reasoning)
    if(TTON_Utils.IsSexLabInCharge())
        TTON_Debug.warn("EscalateToSex: OStimNet is disabled while SkyrimNet_SexLab has control.")
        return
    endif

    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID))
        TTON_Debug.warn("EscalateToSex: actor is not in an active OStim thread.")
        return
    endif

    string threadType = OStimNet.GetThreadType(ThreadID)
    if(threadType != "care" && threadType != "dance")
        TTON_Debug.warn("EscalateToSex: thread " + ThreadID + " type '" + threadType + "' is not eligible for escalation.")
        return
    endif

    string currentIntent = OStimNet.GetThreadIntent(ThreadID)
    bool allowAgg = SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.settings.enableAggressiveIntent", false)
    if(currentIntent != "romantic" && currentIntent != "lustful" && currentIntent != "transactional" && currentIntent != "dom" && !(allowAgg && currentIntent == "aggressive"))
        TTON_Debug.warn("EscalateToSex: thread " + ThreadID + " intent '" + currentIntent + "' is not eligible for escalation.")
        return
    endif

    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("EscalateToSex: cannot escalate during undressing.")
        return
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("EscalateToSex", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action EscalateToSex is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    Actor[] allActors = OThread.GetActors(ThreadID)
    Actor[] secondaryActors = PapyrusUtil.RemoveActor(allActors, akActor)

    string json = "{ \"intent\": \"" + SanitizeJsonString(intent) + "\", \"isSexual\": true, \"threadType\": \"" + SanitizeJsonString(threadType) + "\" }"
    int result = OStimNet.ShowConfirmationModal("EscalateToSex", OActorUtil.ToArray(akActor), secondaryActors, json)
    if(result == -1 || result == 1 || result == 2)
        TTON_Debug.warn("EscalateToSex declined or failed modal (code=" + result + ").")
        return
    endif

    Debug.Notification("Evaluating escalation into a sexual encounter...")
    string evalId = "eval_" + Utility.RandomInt(0, 999999)
    int startGen = OStimNet.GetLocationGeneration()
    StorageUtil.SetIntValue(none, "TTON_EvalGen_" + evalId, startGen)
    StorageUtil.SetIntValue(none, "TTON_EscalateThread_" + evalId, ThreadID)
    StorageUtil.SetStringValue(none, "TTON_EscalateFromType_" + evalId, threadType)

    string fullReason = reasoning
    if(intent != "")
        fullReason = "Escalating ongoing " + threadType + " scene into " + intent + " sex: " + reasoning
    elseif(fullReason == "")
        fullReason = "Escalating ongoing " + threadType + " scene into a sexual encounter."
    endif
    OStimNet.EvaluatePreStartSexualScene(allActors, evalId, fullReason)
EndFunction

;==========================================================================
; Start New Sex Action
; This action allows NPCs to initiate new sexual encounters with up to 4 participants - total up to 5 participants including speaking npc.
;==========================================================================

; Starts a new sexual encounter with specified participants
; @param akActor The initiating actor
; @param contextJson The context data in JSON format
; @param paramsJson The parameters containing participant info and encounter type
Function StartSexActionExecute(Actor akActor, Actor participant1, Actor participant2, Actor participant3, Actor participant4, string reason)
    TTON_Debug.debug("StartSexActionExecute called with actor: " + TTON_Utils.GetActorName(akActor) + ", participants: " + TTON_Utils.GetActorName(participant1) + ", " + TTON_Utils.GetActorName(participant2) + ", " + TTON_Utils.GetActorName(participant3) + ", " + TTON_Utils.GetActorName(participant4) + ", reason: " + reason)
    if(TTON_Utils.IsSexLabInCharge())
        TTON_Debug.warn("OStimNet is disabled while SkyrimNet_SexLab has control of player scenes.")
        return
    endif

    ; check if any of potential participants are already in other ostim threads
    if(TTON_Utils.IsActorBusyWithScenes(akActor) || TTON_Utils.IsActorBusyWithScenes(participant1) || TTON_Utils.IsActorBusyWithScenes(participant2) || TTON_Utils.IsActorBusyWithScenes(participant3) || TTON_Utils.IsActorBusyWithScenes(participant4))
        TTON_Debug.warn("Can't start new OStim scene one or more of potential participants is already a part of ongoing OStim/Sexlab thread.")
        return
    endif

    if(akActor == participant1)
        participant1 = none
    elseif(akActor == participant2)
        participant2 = none
    elseif(akActor == participant3)
        participant3 = none
    elseif(akActor == participant4)
        participant4 = none
    endif
    if(participant1)
        if(participant1 == participant2)
            participant2 = none
        elseif(participant1 == participant3)
            participant3 = none
        elseif(participant1 == participant4)
            participant4 = none
        endif
    endif
    if(participant2)
        if(participant2 == participant3)
            participant3 = none
        elseif(participant2 == participant4)
            participant4 = none
        endif
    endif
    if(participant3)
        if(participant3 == participant4)
            participant4 = none
        endif
    endif

    Actor[] actors = OActorUtil.ToArray(akActor, participant1, participant2, participant3, participant4)

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("StartNewSex", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action StartNewSex is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    TTON_Utils.SetActorsPending(actors, true)

    string json = "{ \"activity\": \"\", \"intent\": \"\", \"isSexual\": true, \"positions\": \"\", \"furniture\": \"\" }"
    int result = OStimNet.ShowConfirmationModal("StartNewSexPreEval", OActorUtil.ToArray(akActor), PapyrusUtil.RemoveActor(actors, akActor), json)
    bool earlyReturn = result == -1 || result == 1 || result == 2

    if(result == -1)
        TTON_Debug.warn("Failed to show confirmation modal for StartNewSexPreEval action.")
    endif

    if(result == 1 || result == 2)
        TTON_Debug.warn("Player declined StartNewSexPreEval action.")
    endif

    if(earlyReturn)
        TTON_Utils.SetActorsPending(actors, false)
        return
    endif

    Debug.Notification("Finalizing sexual scene details before starting the scene...")
    string evalId = "eval_" + Utility.RandomInt(0, 999999)
    int startGen = OStimNet.GetLocationGeneration()
    StorageUtil.SetIntValue(none, "TTON_EvalGen_" + evalId, startGen)
    OStimNet.EvaluatePreStartSexualScene(actors, evalId, reason)
EndFunction

;==========================================================================
; Change Scene Action (RAG)
; This action allows NPCs to transition to a new sexual scene/pose matching dialogue
;==========================================================================

Function ChangeSexSceneRagExecute(Actor akActor, Actor initiator, string reasoning)
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID))
        TTON_Debug.warn("ChangeSexScene action: actor is not in an active OStim thread.")
        return
    endif

    if(!initiator || OActor.GetSceneID(initiator) != ThreadID)
        initiator = akActor
    endif

    if(OStimNet.GetThreadType(ThreadID) != "sexual")
        TTON_Debug.warn("ChangeSexScene action: thread " + ThreadID + " is not a sexual thread.")
        return
    endif

    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("ChangeSexScene action: cannot change scene during undressing.")
        return
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("ChangeSexScenePosition", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action ChangeSexScene is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    string proposedSceneId = TTON_OStimIntegration.SearchOStimSceneChange(akActor, OStimNet.GetThreadIntent(ThreadID), initiator, reasoning)
    if(proposedSceneId == "" || !OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID || OStimNet.GetThreadType(ThreadID) != "sexual")
        TTON_Debug.warn("ChangeSexScene action: no proposed scene found or thread ended/changed before confirmation.")
        return
    endif
    if(proposedSceneId == OThread.GetScene(ThreadID))
        TTON_Debug.debug("ChangeSexScene action: proposed scene matches current active scene; skipping.")
        return
    endif
    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("ChangeSexScene action: thread entered undressing before confirmation.")
        return
    endif

    Actor[] allActors = OThread.GetActors(ThreadID)
    Actor[] secondaryActors = PapyrusUtil.RemoveActor(allActors, akActor)
    string json = "{ \"isSexual\": true, \"sceneId\": \"" + SanitizeJsonString(proposedSceneId) + "\" }"
    int result = OStimNet.ShowConfirmationModal("ChangeSexScenePosition", OActorUtil.ToArray(akActor), secondaryActors, json)

    if(result == -1)
        TTON_Debug.warn("Failed to show confirmation modal for ChangeSexScene action.")
        return
    endif

    if(result == 1 || result == 2)
        TTON_Debug.warn("Player declined ChangeSexScene action.")
        return
    endif

    if(!OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID || OStimNet.GetThreadType(ThreadID) != "sexual" || OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        return
    endif

    OThread.WarpTo(ThreadID, proposedSceneId, 5)
EndFunction

;==========================================================================
; Change Intent Action
; This action allows NPCs to change their current sexual intent
;==========================================================================


; Changes the sexual intent in an ongoing encounter
; @param akActor The actor requesting the intent change
; @param contextJson The context data in JSON format
; @param paramsJson The parameters containing the new intent
; @returns True if the intent was successfully changed
Function ChangeSexSceneIntentExecute(Actor akActor, Actor initiator, string intent, string reasoning)
    if(intent == "")
        TTON_Debug.warn("No parameters provided for ChangeSexSceneIntent action.")
        return
    endif

    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID) || OStimNet.GetThreadType(ThreadID) != "sexual")
        TTON_Debug.warn("ChangeSexSceneIntent action: thread " + ThreadID + " is not an active sexual thread.")
        return
    endif

    if(!initiator || OActor.GetSceneID(initiator) != ThreadID)
        initiator = akActor
    endif

    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("ChangeSexSceneIntent action: cannot change intent during undressing.")
        return
    endif

    string currentIntent = OStimNet.GetThreadIntent(ThreadID)

    if(intent == currentIntent)
        TTON_Debug.warn("ChangeSexSceneIntent action: intent is already set to " + intent + ".")
        return
    endif

    if(intent == "aggressive" && !SkyrimNetApi.GetConfigBool("Plugin_OStimNet", "tton.settings.enableAggressiveIntent", "false"))
        intent = "dom"
        if(intent == currentIntent)
            TTON_Debug.warn("ChangeSexSceneIntent action: fallback intent is already set to " + intent + ".")
            return
        endif
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("ChangeSexSceneIntent", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action ChangeSexSceneIntent is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    Actor[] newMainActors = OActorUtil.ToArray(initiator)
    string proposedSceneId = TTON_OStimIntegration.SearchOStimSceneChange(akActor, intent, initiator, reasoning, "", newMainActors)
    if(!OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID || OStimNet.GetThreadType(ThreadID) != "sexual" || OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("ChangeSexSceneIntent action: thread ended, changed, or entered undressing before confirmation.")
        return
    endif
    if(proposedSceneId != "" && proposedSceneId == OThread.GetScene(ThreadID))
        proposedSceneId = ""
    endif

    Actor[] allActors = OThread.GetActors(ThreadID)
    Actor[] secondaryActors = PapyrusUtil.RemoveActor(allActors, akActor)
    string json = "{ \"intent\": \"" + SanitizeJsonString(intent) + "\", \"sceneId\": \"" + SanitizeJsonString(proposedSceneId) + "\", \"leadActorId\": " + initiator.GetFormID() + " }"
    int result = OStimNet.ShowConfirmationModal("ChangeSexSceneIntent", OActorUtil.ToArray(akActor), secondaryActors, json)

    if(result == -1)
        TTON_Debug.warn("Failed to show confirmation modal for ChangeSexSceneIntent action.")
        return
    endif

    if(result == 1 || result == 2)
        TTON_Debug.warn("Player declined ChangeSexSceneIntent action.")
        return
    endif

    if(!OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID || OStimNet.GetThreadType(ThreadID) != "sexual" || OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        return
    endif

    OStimNet.SetThreadIntent(ThreadID, intent, newMainActors)
    if(proposedSceneId != "")
        OThread.WarpTo(ThreadID, proposedSceneId, 5)
    endif
EndFunction

;==========================================================================
; Invite Others Action
; This action allows NPCs to invite others to join their ongoing sexual encounter
;==========================================================================

; Handles the invitation of new participants to an ongoing sexual encounter
; @param akActor The actor sending the invitation
; @param contextJson The context data in JSON format
; @param paramsJson The parameters containing target actors to invite
Bool Function InviteToYourSexExecute(Actor akActor, Actor participant1, Actor participant2, Actor participant3, string reason)
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1)
        TTON_Debug.warn("InviteToYourSex action: actor " + TTON_Utils.GetActorName(akActor) + " is not in an active OStim thread.")
        return false
    endif
    if(OStimNet.GetThreadType(ThreadID) != "sexual")
        TTON_Debug.warn("InviteToYourSex action: thread " + ThreadID + " is not a sexual thread.")
        return false
    endif
    Actor[] currentActors = OThread.GetActors(ThreadID)
    int currentActorsLength = currentActors.Length
    ; max participants in current ostim scenes is 5, if it is already 5 skip this action
    if(currentActorsLength >= 5)
        return false
    endif

    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("InviteToYourSex action: cannot invite others during undressing.")
        return false
    endif

    Actor[] rawCandidates = OActorUtil.ToArray(participant1, participant2, participant3)
    Actor[] candidates = PapyrusUtil.RemoveActor(PapyrusUtil.GetDiffActor(rawCandidates, currentActors, false, false), none)
    candidates = PapyrusUtil.RemoveActor(candidates, akActor)

    ; OStim scenes animations at this time can support up to 5 participants total
    int maxInvitees = 5 - currentActorsLength
    Actor[] newParticipants = OActorUtil.EmptyArray()
    int i = 0
    while(i < candidates.Length && newParticipants.Length < maxInvitees)
        Actor candidate = candidates[i]
        if(candidate && !TTON_Utils.IsActorBusyWithScenes(candidate))
            newParticipants = PapyrusUtil.PushActor(newParticipants, candidate)
        elseif(candidate)
            TTON_Debug.warn("InviteToYourSex action: skipping busy actor " + TTON_Utils.GetActorName(candidate) + ".")
        endif
        i += 1
    endwhile

    if(newParticipants.Length == 0)
        TTON_Debug.warn("InviteToYourSex action: no valid outside participants to invite.")
        return false
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("InviteToYourSex", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action InviteToYourSex is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return false
    endif

    TTON_Utils.SetActorsPending(newParticipants, true)
    Actor player = TTON_JData.GetPlayer()
    bool isPlayerInvitee = PapyrusUtil.CountActor(newParticipants, player) > 0
    string playerStatus = "participant"
    if(isPlayerInvitee)
        playerStatus = "invitee"
    endif
    int result = OStimNet.ShowConfirmationModal("InviteToYourSex", OActorUtil.ToArray(akActor), newParticipants, "{ \"playerStatus\": \"" + playerStatus + "\" }")
    bool earlyReturn = result == -1 || result == 1 || result == 2
    if(result == -1)
        TTON_Debug.warn("Failed to show confirmation modal for InviteToYourSex action.")
        newParticipants = PapyrusUtil.RemoveActor(newParticipants, player)
    endif

    if(result == 1 || result == 2)
        TTON_Debug.warn("Player declined InviteToYourSex action.")
        newParticipants = PapyrusUtil.RemoveActor(newParticipants, player)
    endif

    if(earlyReturn)
        if(isPlayerInvitee)
            Debug.Notification("Player declined invitation to join the scene. Invitation will be sent to other participants if applicable.")
            newParticipants = PapyrusUtil.RemoveActor(newParticipants, player)
        else
            TTON_Utils.SetActorsPending(newParticipants, false)
            return false
        endif
    endif

    if(newParticipants.Length == 0)
        TTON_Debug.warn("No valid participants to invite for InviteToYourSex action after player response.")
        return false
    endif

    string evalId = "eval_" + Utility.RandomInt(0, 999999)
    int startGen = OStimNet.GetLocationGeneration()
    StorageUtil.SetIntValue(none, "TTON_EvalGen_" + evalId, startGen)
    int queued = OStimNet.EvaluateInviteToSex(akActor, newParticipants, ThreadID, evalId, reason)
    if(queued == 0)
        TTON_Utils.SetActorsPending(newParticipants, false)
        return false
    endif
    return true
EndFunction

;==========================================================================
; Join Sex Action
; This action allows NPCs to join an ongoing sexual encounter they are observing
;==========================================================================


; Handles joining an ongoing sexual encounter
; @param akActor The actor joining the scene
; @param contextJson The context data in JSON format
; @param paramsJson The parameters containing the target actor to interact with
; @returns True if successfully joined the scene
Bool Function JoinOngoingSexActionExecute(Actor akActor, Actor participant1, string intent, string reasoning)
    if(!akActor || !participant1)
        return false
    endif
    int ThreadID = OActor.GetSceneID(participant1)
    if(ThreadID == -1)
        TTON_Debug.warn("JoinOngoingSex action: target " + TTON_Utils.GetActorName(participant1) + " is not in an active OStim thread.")
        return false
    endif
    if(OStimNet.GetThreadType(ThreadID) != "sexual")
        TTON_Debug.warn("JoinOngoingSex action: target thread " + ThreadID + " is not a sexual thread.")
        return false
    endif
    if(OActor.GetSceneID(akActor) == ThreadID || TTON_Utils.IsActorBusyWithScenes(akActor))
        TTON_Debug.warn("JoinOngoingSex action: actor " + TTON_Utils.GetActorName(akActor) + " is already busy in a scene.")
        return false
    endif
    Actor[] actors = OThread.GetActors(ThreadID)
    int currentActorsLength = actors.Length
    ; max participants in current ostim scenes is 5, if it is already 5 skip this action
    if(currentActorsLength >= 5)
        return false
    endif

    if(OStimNet.IsThreadUndressing(ThreadID) || StorageUtil.IntListHas(none, "TTONUndressing_ActiveThreads", ThreadID))
        TTON_Debug.warn("JoinOngoingSex action: cannot join during undressing.")
        return false
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("JoinOngoingSex", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action JoinOngoingSex is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return false
    endif

    TTON_Utils.SetActorPending(akActor, true)

    string joinJson = "{ \"intent\": \"" + SanitizeJsonString(intent) + "\", \"isSexual\": true }"
    int result = OStimNet.ShowConfirmationModal("JoinOngoingSex", OActorUtil.ToArray(akActor), actors, joinJson)
    bool earlyReturn = result == -1 || result == 1 || result == 2
    if(result == -1)
        TTON_Debug.warn("Failed to show confirmation modal for JoinOngoingSex action.")
    endif

    if(result == 1 || result == 2)
        TTON_Debug.warn("Player declined JoinOngoingSex action.")
    endif

    if(earlyReturn)
        TTON_Utils.SetActorPending(akActor, false)
        return false
    endif

    string evalId = "eval_" + Utility.RandomInt(0, 999999)
    int startGen = OStimNet.GetLocationGeneration()
    StorageUtil.SetIntValue(none, "TTON_EvalGen_" + evalId, startGen)
    int queued = OStimNet.EvaluateJoinOngoingSex(akActor, ThreadID, evalId, reasoning)
    if(queued == 0)
        TTON_Utils.SetActorPending(akActor, false)
        return false
    endif
    return true
EndFunction

;==========================================================================
; Change Pace Action
; This action allows NPCs to change the speed and intensity of the current sexual activity
;==========================================================================

; Changes the pace of the current sexual activity
; @param akActor The actor changing the pace
; @param contextJson The context data in JSON format
; @param paramsJson The parameters containing the desired speed change
Function ChangeSexScenePaceActionExecute(Actor akActor, string speed)
    int ThreadId = OActor.GetSceneID(akActor)
    if(ThreadId == -1 || OStimNet.GetThreadType(ThreadId) != "sexual")
        return
    endif
    if(speed != "increase" && speed != "decrease")
        return
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("ChangeSexPace", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action ChangeSexPace is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    TTON_OStimIntegration.OStimChangeSpeed(ThreadId, speed)
EndFunction

;==========================================================================
; Stop Sex Action
; This action allows NPCs to end their current sexual encounter
;==========================================================================


; Stops the current sexual encounter
; @param akActor The actor stopping the scene
; @param contextJson The context data in JSON format
; @param paramsJson The parameters data in JSON format
Function StopSexActionExecute(Actor akActor)
    int ThreadID = OActor.GetSceneID(akActor)
    if(ThreadID == -1 || !OThread.IsRunning(ThreadID))
        return
    endif

    int cooldownResult = OStimNet.CheckAndSetActionCooldown("StopSex", OActorUtil.ToArray(akActor))
    if(cooldownResult == 1)
        TTON_Debug.warn("Action StopSex is on cooldown for " + TTON_Utils.GetActorName(akActor) + ".")
        return
    endif

    Actor[] allActors = OThread.GetActors(ThreadID)
    Actor[] secondaryActors = PapyrusUtil.RemoveActor(allActors, akActor)
    string threadType = OStimNet.GetThreadType(ThreadID)

    int result = OStimNet.ShowConfirmationModal("StopSex", OActorUtil.ToArray(akActor), secondaryActors, "{ \"threadType\": \"" + SanitizeJsonString(threadType) + "\" }")

    if(result == -1)
        TTON_Debug.warn("Failed to show confirmation modal for StopSex action.")
        return
    endif

    if(result == 1 || result == 2)
        TTON_Debug.warn("Player declined StopSex action.")
        return
    endif

    if(!OThread.IsRunning(ThreadID) || OActor.GetSceneID(akActor) != ThreadID)
        return
    endif
    TTON_OStimIntegration.StopOStim(akActor)
EndFunction

Function SpectatorOfSexActionExecute(Actor akActor, Actor target)
    if(!target)
        TTON_Debug.warn("SpectatorOfSexActionExecute: target actor not found in paramsJson")
        return
    endif

    int ThreadID = OActor.GetSceneID(target)

    if(ThreadID == -1)
        TTON_Debug.warn("SpectatorOfSexActionExecute: actor is not in a valid OStim scene")
        return
    endif

    TTON_Debug.debug("SpectatorOfSexActionExecute: " + TTON_Utils.GetActorName(akActor) + "->" + TTON_Utils.GetActorName(target))

    OStimNet.AddSpectator(akActor, ThreadID, target)
EndFunction

Function SpectatorOfSexFleeActionExecute(Actor akActor)
    TTON_Debug.debug("SpectatorOfSexFleeActionExecute: " + TTON_Utils.GetActorName(akActor))
    if(akActor.IsInFaction(TTON_JData.GetSpectatorFaction()))
        TTON_Spectators.MakeSpectatorFlee(akActor)
    endif
EndFunction

;==========================================================================
; Pullout Decision Action
; Receiver or giver indicates whether to pull out or finish inside.
;==========================================================================

Function PulloutDecisionExecute(Actor akActor, string decision, string reasoning)
    TTON_Debug.debug("PulloutDecisionExecute: actor=" + TTON_Utils.GetActorName(akActor) + ", decision=" + decision + ", reasoning=" + reasoning)
    if (!akActor)
        return
    endif
    OStimNet.SetPulloutDecision(akActor, decision)
EndFunction


