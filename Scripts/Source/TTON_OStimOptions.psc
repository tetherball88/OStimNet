scriptname TTON_OStimOptions

Function ChangeIntentRomantic(string stateVal) global
    ChangeIntent("romantic")
EndFunction

Function ChangeIntentLustful(string stateVal) global
    ChangeIntent("lustful")
EndFunction

Function ChangeIntentTransactional(string stateVal) global
    ChangeIntent("transactional")
EndFunction

Function ChangeIntentDom(string stateVal) global
    ChangeIntent("dom")
EndFunction

Function ChangeIntentAggressive(string stateVal) global
    ChangeIntent("aggressive")
EndFunction

Function ChangeIntent(string intent) global
    OStimNet.ShowThreadRolesModal(0, intent)
EndFunction

Function ChangeActorsRoles(string stateVal) global
    OStimNet.ShowThreadRolesModal(0, "")
EndFunction

Function EscalateToSex(string stateVal) global
    if(!OThread.IsRunning(0))
        return
    endif
    string tt = OStimNet.GetThreadType(0)
    if(tt != "dance" && tt != "care")
        Debug.Notification("OStimNet: Current scene is already sexual.")
        return
    endif
    Actor[] actors = OThread.GetActors(0)
    if(actors.Length == 0)
        return
    endif
    string curIntent = OStimNet.GetThreadIntent(0)
    if(curIntent == "" || curIntent == "platonic" || curIntent == "unset")
        curIntent = "lustful"
    endif
    Actor[] main = OStimNet.GetMainActors(0)
    Actor[] secondary = OStimNet.GetSecondaryActors(0)
    if(main.Length == 0)
        main = OActorUtil.ToArray(actors[0])
        secondary = PapyrusUtil.RemoveActor(actors, actors[0])
    endif
    TTON_OStimIntegration.EscalateThreadToSex(0, main, secondary, curIntent, "", "Player manually escalated the " + tt + " scene into sex.", "false")
EndFunction
