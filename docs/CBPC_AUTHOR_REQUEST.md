# Request to Shizof: physics-state query, and permission for an AI-assisted addon

Draft for the user to send (CBPC Nexus page, mod 21224: Posts, or a private
message to Shizof). Not sent by the agent. Updated 2026-12-21 for CBPC 1.8.2;
the earlier 1.7.3 version is in git history.

Notes for the user, not part of the message:

- The CBPC 1.8.2 `LICENSE` says the source is not for feeding to AI. The 1.7.3
  copy does not have that line. The agent read the 1.8.2 source on 2026-12-21
  before noticing it. The message says so; check that the wording is right for you.
- The code sketch from the 1.7.3 draft was removed, because it was AI-written from
  his source.
- Do not start the CBPC addon, and do not give an AI more of the 1.8.2 source,
  until he answers.

---

**Subject:** Physics-state query for the plugin interface, and a permission question

Hi Shizof,

I'm the author of Schlong Physics Swapper (SPS, Nexus 188174). SPS hands the six
`NPC Genitals01-06` bones between Faster HDT-SMP and CBPC, using your
`StartPhysics` / `StopPhysics`. Thank you for those, and for the new plugin
interface in 1.8.2.

I have one permission question and one feature request.

**1. Permission**

I build SPS with an AI coding assistant. I direct the design and test in game. The
assistant read your 1.8.2 source while helping me plan an addon, before noticing the
line in your licence about not feeding the source to AI. I'm sorry about that. It has
been told not to read any more of it unless you say it's fine.

The addon would be a small, separate SKSE plugin that requires the normal CBPC. It
would be free and open source, credit you, and not include or modify CBPC. Its main
job would be to stop CBPC on those six bones right after a game load, while SMP owns
them, by calling your plugin interface.

- Are you OK with me making that addon with AI assistance, given what happened?
- May the assistant use your interface header (`cbpcinterface001.h`), or the rest of
  the source? If not, I'll keep it away from both.

**2. Feature request: is CBPC moving this bone?**

FSMP tells SPS the previous state of each bone, so SPS can confirm the SMP side of a
handoff. I can't find a way to ask CBPC the same thing, so SPS only knows that it sent
the command.

Would you consider a read-only query in a future interface version? For example:

```cpp
// -1 = unknown, 0 = not simulated, 1 = simulated
virtual int GetPhysicsState(Actor* actor, const char* nodeName) = 0;
```

"Simulated" would mean CBPC is tracking that bone on that actor, and it isn't stopped
or paused. A Papyrus version would be welcome too, but the plugin interface matters
most, because Papyrus can be busy right after a load.

It would also help after loading a save. CBPC clears its stopped bones then, so a mod
that stopped one has to stop it again, and a query would let it check first.

SPS would treat this as optional and keep working as it does now without it.

If the answer to either is no, that's fine, and I'll respect it. Thanks for reading,
and for CBPC.

snowman12356 (Schlong Physics Swapper)
