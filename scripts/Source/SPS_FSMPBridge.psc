Scriptname SPS_FSMPBridge Hidden

Int Function GetSPSBridgeVersion() Global
    Return 13
EndFunction

Bool Function EnterOperation(String token) Global Native
Bool Function OperationCurrent(String token) Global Native
Bool Function QueueResetBarrier(String token) Global Native
Bool Function ResetBarrierPassed(String token) Global Native

; Actor-scoped guards for managed NPC ownership. These are separate from the
; player entry points: a token resolves to one actor, and every mutation below
; re-checks it so a removed, reloaded or superseded NPC target is rejected
; instead of silently resolving to the player.
Bool Function OwnershipRequestCurrent(String token, Actor targetActor) Global Native
Actor Function ResolveOwnershipRequest(String token) Global Native

; CBPC release right after a game load. CBPC forgets its stop flags on every load
; and then simulates the shaft next to SMP until SPS stops it. This only stops CBPC
; on the six bones: no FSMP call, no pose, no reset. It is a function of its own so
; the plugin can send it together with the version query, without waiting for that
; answer: a bridge that is too old does not have it and nothing runs.
; Same result layout as SetPlayerOwnerV3; no bone is sampled.
Int[] Function ReleasePlayerCBPC(String token) Global
    Int[] result = new Int[4]
    result[1] = -1
    result[3] = -1
    If !EnterOperation(token)
        Return result
    EndIf
    Actor targetActor = Game.GetPlayer()
    If targetActor == None
        Return result
    EndIf
    String[] bones = GetPhysicsBones()
    result[2] = bones.Length
    If !StopPlayerCBPC(token, targetActor, bones)
        Return result
    EndIf
    If OperationCurrent(token) && targetActor.Is3DLoaded()
        result[0] = 1
    EndIf
    Return result
EndFunction

; Stops CBPC on the bones. False when the operation went stale or the player's 3D unloaded.
Bool Function StopPlayerCBPC(String token, Actor targetActor, String[] bones) Global
    Int index = 0
    While index < bones.Length
        If !OperationCurrent(token) || !targetActor.Is3DLoaded()
            Return False
        EndIf
        CBPCPluginScript.StopPhysics(targetActor, bones[index])
        index += 1
    EndWhile
    Return True
EndFunction

; Waits up to 10 s for FSMP's queued reset. False when it never passed or the operation went stale.
Bool Function WaitForPlayerReset(String token, Actor targetActor) Global
    If !QueueResetBarrier(token)
        Return False
    EndIf
    Int barrierWaits = 0
    While !ResetBarrierPassed(token)
        If !OperationCurrent(token) || !targetActor.Is3DLoaded() || barrierWaits >= 100
            Return False
        EndIf
        barrierWaits += 1
        Utility.Wait(0.1)
    EndWhile
    Return True
EndFunction

; One lease covers preparation, settling and the final owner. Expired tokens
; cannot start work or be overtaken while their stack is still running.
; preparation: 0 ordinary handoff, 1 full player reset, 3 SMP-off drift probe only,
; 6 clean soft rest bake. Later steps are rejected if the player's 3D unloads.
; Every reset-barrier wait is bounded: a barrier that never passes ends the stack
; instead of holding the lease.
; The bones are sampled again after an SMP enable. FSMP returns
; the state before the call and does not change a bone that is already dynamic,
; so a true entry on that second call is proof the bone is dynamic. A false
; entry is still "kinematic or not found" and proves nothing. CBPC's
; StartPhysics and StopPhysics return nothing and are not part of this proof.
;   result[0] = 1 when the operation is still valid and the player 3D is present
;   result[1] = managed bones that were DYNAMIC at the disable sample, or -1
;               when this path never sampled a disable. A false entry is never
;               proof that SMP let go.
;   result[2] = bone array length
;   result[3] = managed bones DYNAMIC on the post-enable sample, or -1 when
;               this path did not ask SMP to take the bones. Equal to result[2]
;               is the only certain SMP handoff.
Int[] Function SetPlayerOwnerV3(String token, Bool useCBPC, Int preparation, Int softBend) Global
    Int[] result = new Int[4]
    result[1] = -1
    result[3] = -1
    If !EnterOperation(token)
        Return result
    EndIf
    Actor targetActor = Game.GetPlayer()
    If targetActor == None || !targetActor.Is3DLoaded() || !OperationCurrent(token)
        Return result
    EndIf
    String[] bones = GetPhysicsBones()
    result[2] = bones.Length
    If preparation == 3
        If !useCBPC || !OperationCurrent(token) || !targetActor.Is3DLoaded()
            Return result
        EndIf
        result[1] = CountDynamicBones(DynamicHDT.TogglePhysics(targetActor, bones, false))
        If OperationCurrent(token) && targetActor.Is3DLoaded()
            result[0] = 1
        EndIf
        Return result
    EndIf
    If preparation == 6
        ; Clean soft rest bake. A reset bakes SMP's rest frame from
        ; the bones' pose at that moment (FSMP builds each joint frame from the
        ; current transforms), so resetting while SMP still drives a swinging or
        ; scene-stretched shaft bakes that pose in. Hand the six bones to the
        ; animation first, play the resting clip and let it blend in, then
        ; rebuild: the full reset creates new, dynamic SMP bodies from that pose,
        ; so the final TogglePhysics(true) is only the proof sample.
        ; softBend: 0-18 = SOSBend(softBend - 9), else no clip.
        If useCBPC
            Return result
        EndIf
        If !StopPlayerCBPC(token, targetActor, bones)
            Return result
        EndIf
        If !OperationCurrent(token) || !targetActor.Is3DLoaded()
            Return result
        EndIf
        result[1] = CountDynamicBones(DynamicHDT.TogglePhysics(targetActor, bones, false))
        If !OperationCurrent(token) || !targetActor.Is3DLoaded()
            Return result
        EndIf
        If softBend >= 0 && softBend <= 18
            Debug.SendAnimationEvent(targetActor, "SOSBend" + (softBend - 9))
        EndIf
        Utility.Wait(0.9)
        If !OperationCurrent(token) || !targetActor.Is3DLoaded()
            Return result
        EndIf
        DynamicHDT.ResetPhysics(targetActor, true)
        If !WaitForPlayerReset(token, targetActor)
            Return result
        EndIf
        Utility.Wait(0.4)
        If !OperationCurrent(token) || !targetActor.Is3DLoaded()
            Return result
        EndIf
        result[3] = CountDynamicBones(DynamicHDT.TogglePhysics(targetActor, bones, true))
        If OperationCurrent(token) && targetActor.Is3DLoaded()
            result[0] = 1
        EndIf
        Return result
    EndIf
    If preparation == 1
        If softBend >= 0
            Debug.SendAnimationEvent(targetActor, "SOSFlaccid")
            ; The reset below bakes SMP's rest frame from the current pose, so
            ; give the graph time to start the event. The engine's own spacing
            ; between calls cannot be relied on (OpenPapyrus runs them together).
            Utility.Wait(0.1)
            If !OperationCurrent(token) || !targetActor.Is3DLoaded()
                Return result
            EndIf
            ; Experimental: SPS_PoseAngle rotates GenBase, but the SOS/TNG
            ; animation graph rewrites that bone every frame, so the angle does
            ; not persist. SOS AE 4.0.0 removed SOSAE_SKSE.SetSchlongBend.
            SPS_PoseAngle.SetActorPoseAngle(targetActor, softBend, -1.0)
            If !OperationCurrent(token) || !targetActor.Is3DLoaded()
                Return result
            EndIf
        EndIf
        DynamicHDT.ResetPhysics(targetActor, true)
        If !WaitForPlayerReset(token, targetActor)
            Return result
        EndIf
        Utility.Wait(0.75)
    EndIf
    If !OperationCurrent(token) || !targetActor.Is3DLoaded()
        Return result
    EndIf
    If useCBPC
        result[1] = CountDynamicBones(DynamicHDT.TogglePhysics(targetActor, bones, false))
        Utility.Wait(0.25)
        Int index = 0
        While index < bones.Length
            If !OperationCurrent(token) || !targetActor.Is3DLoaded()
                Return result
            EndIf
            CBPCPluginScript.StartPhysics(targetActor, bones[index])
            index += 1
        EndWhile
    Else
        If !StopPlayerCBPC(token, targetActor, bones)
            Return result
        EndIf
        Utility.Wait(0.25)
        If !OperationCurrent(token) || !targetActor.Is3DLoaded()
            Return result
        EndIf
        DynamicHDT.TogglePhysics(targetActor, bones, true)
        If !OperationCurrent(token) || !targetActor.Is3DLoaded()
            Return result
        EndIf
        result[3] = CountDynamicBones(DynamicHDT.TogglePhysics(targetActor, bones, true))
    EndIf
    If OperationCurrent(token) && targetActor.Is3DLoaded()
        result[0] = 1
    EndIf
    Return result
EndFunction

; Actor-scoped ownership handoff for an explicitly managed NPC. This mirrors the
; ordering of SetPlayerOwnerV3 without the player-only steps: no SOS flaccid
; event and no soft-pose bend, because those are driven by player settings and
; would fight the NPC's own configured pose. ResetPhysics runs only for
; preparation 5, which the plugin requests once after a CBPC to SMP handoff.
;
; preparation: 0 ordinary handoff, 5 reset only (SMP target;
; DynamicHDT.ResetPhysics and nothing else).
; The caller must already hold the managed-actor lease; this function verifies
; the resolved actor on both sides of every engine mutation.
;   result[0] = 1 when the operation stayed current through the final step
;   result[1] = managed bones DYNAMIC at the disable sample, or -1 if unsampled
;   result[2] = managed bone array length
;   result[3] = managed bones DYNAMIC after the SMP enable, or -1 when the
;               target is CBPC. Equal to result[2] is the only certain sample.
Int[] Function SetActorOwnerV3(String token, Bool useCBPC, Int preparation) Global
    Int[] result = new Int[4]
    result[1] = -1
    result[3] = -1
    If !EnterOperation(token)
        Return result
    EndIf
    Actor targetActor = ResolveOwnershipRequest(token)
    If targetActor == None || !OwnershipRequestCurrent(token, targetActor) || !OperationCurrent(token)
        Return result
    EndIf
    String[] bones = GetPhysicsBones()
    result[2] = bones.Length
    Int index = 0
    If preparation == 5
        If useCBPC
            Return result
        EndIf
        DynamicHDT.ResetPhysics(targetActor, true)
        If !QueueResetBarrier(token)
            Return result
        EndIf
        Int barrierWaits = 0
        While !ResetBarrierPassed(token)
            If !OwnershipRequestCurrent(token, targetActor) || !OperationCurrent(token) || barrierWaits >= 100
                Return result
            EndIf
            barrierWaits += 1
            Utility.Wait(0.1)
        EndWhile
        Utility.Wait(0.75)
        If !OwnershipRequestCurrent(token, targetActor) || !OperationCurrent(token)
            Return result
        EndIf
        result[3] = CountDynamicBones(DynamicHDT.TogglePhysics(targetActor, bones, true))
        If OwnershipRequestCurrent(token, targetActor) && OperationCurrent(token)
            result[0] = 1
        EndIf
        Return result
    EndIf
    If !OwnershipRequestCurrent(token, targetActor) || !OperationCurrent(token)
        Return result
    EndIf
    If useCBPC
        result[1] = CountDynamicBones(DynamicHDT.TogglePhysics(targetActor, bones, false))
        Utility.Wait(0.25)
        While index < bones.Length
            If !OwnershipRequestCurrent(token, targetActor) || !OperationCurrent(token)
                Return result
            EndIf
            CBPCPluginScript.StartPhysics(targetActor, bones[index])
            index += 1
        EndWhile
    Else
        While index < bones.Length
            If !OwnershipRequestCurrent(token, targetActor) || !OperationCurrent(token)
                Return result
            EndIf
            CBPCPluginScript.StopPhysics(targetActor, bones[index])
            index += 1
        EndWhile
        Utility.Wait(0.25)
        If !OwnershipRequestCurrent(token, targetActor) || !OperationCurrent(token)
            Return result
        EndIf
        DynamicHDT.TogglePhysics(targetActor, bones, true)
        If !OwnershipRequestCurrent(token, targetActor) || !OperationCurrent(token)
            Return result
        EndIf
        result[3] = CountDynamicBones(DynamicHDT.TogglePhysics(targetActor, bones, true))
    EndIf
    If OwnershipRequestCurrent(token, targetActor) && OperationCurrent(token)
        result[0] = 1
    EndIf
    Return result
EndFunction

; -1 when FSMP returned no array (missing FSMP, null actor or empty bone list).
; Comparing an array to None logs "Cannot cast from None to Bool[]" on every
; call, so the array is tested as a Bool instead.
Int Function CountDynamicBones(Bool[] previousStates) Global
    If !previousStates
        Return -1
    EndIf
    Int count = 0
    Int index = 0
    While index < previousStates.Length
        If previousStates[index]
            count += 1
        EndIf
        index += 1
    EndWhile
    Return count
EndFunction

String[] Function GetPhysicsBones() Global
    String[] bones = new String[6]
    bones[0] = "NPC Genitals01 [Gen01]"
    bones[1] = "NPC Genitals02 [Gen02]"
    bones[2] = "NPC Genitals03 [Gen03]"
    bones[3] = "NPC Genitals04 [Gen04]"
    bones[4] = "NPC Genitals05 [Gen05]"
    bones[5] = "NPC Genitals06 [Gen06]"
    Return bones
EndFunction