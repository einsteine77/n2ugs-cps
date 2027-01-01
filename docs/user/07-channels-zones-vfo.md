<!-- SPDX-License-Identifier: MIT -->

# Channels, Zones and the VFO

A **channel** is a saved frequency with its mode (FM or DMR) and settings. A **zone** is a named list of channels.
The **VFO** tunes any frequency by hand. Channels and zones come from the codeplug ([Programming the radio](04-programming.md)).

## Changing the channel

- Turn the channel knob, or press **Up** or **Down** on Home, to step through the zone's channels.
- Type the channel's position on Home and press **OK**. For example, **1**, **2**, **OK** goes to channel 12 of the
  zone.
- Type letters of the channel's name on Home (see [Find](05-keys-and-navigation.md#find)) and press **OK** on it.
- Press **OK**, **4** (Zones), focus the zone and press **#**. The zone's channels open. Focus one and press **OK**.

<img src="../ux/screens/160x120i5/zone_channels.png" width="200" alt="A zone's channels">

Changing the channel ends temporary changes, the reply window, digital monitor and a scan.

## Changing the zone

- Press **Next zone** or **Previous zone** ([Key roles](23-radios.md#key-roles) shows which keys these are on your
  radio). The radio shows "Zone:" and the name.
- Or press **OK**, **4** (Zones). The list opens with the current zone focused ("here"). Focus another zone and press
  **OK**. The radio switches to it and returns to Home.
- Or type the zone's name on Home. Find lists zones too.

<img src="../ux/screens/160x120i5/zones.png" width="200" alt="Zones: the VFO and the zones">

The Zones list shows the VFO first, then every zone with its number of channels. Type letters to filter it.

## Making a zone

**OK**, **4** (Zones), then the last row, **Create New Zone**. Type the name and press **OK**. The radio saves the empty zone
and focuses it in the list. Press **#** to open it and add channels with **Add channel**. A channel's own page can
also put it in zones (**Zones** row, [Editing a channel](#editing-a-channel)).

## Editing a zone

A zone's list (**OK**, **4**, focus the zone, **#**) also edits the zone. Each change is saved at once: there is
nothing to save or discard. On a radio without **#**, hold **OK** wherever this section says **#**.

<img src="../ux/screens/160x120i5/zone_actions.png" width="200" alt="Channel actions in a zone">

- **Add channel** (the first row) lists every channel the zone doesn't hold. Type letters or digits to filter it and
  press **OK** on one. It goes after the channel you are on, or at the end of a zone you are not using.
- **#** on a channel opens its actions:

  | Key | Action | Does |
  |---|---|---|
  | 1 | Move up | swaps it with the channel above. The menu stays open, so press **1** again to move it on |
  | 2 | Move down | swaps it with the channel below |
  | 3 | Copy here | opens a copy at the lowest free channel number, named with " 2" added. Change what differs and hold **OK**: the copy is saved and put after the channel in this zone |
  | 4 | Edit channel | opens the channel's settings ([Editing a channel](#editing-a-channel)) |
  | 5 | Share channel to... | sends the channel to another radio or a talkgroup ([Sharing a zone](#sharing-a-zone)) |
  | 6 | Remove from zone | takes it out of this zone. The channel stays in Channels and in any other zone |

- **Zone options** (the last row):

  | Key | Action | Does |
  |---|---|---|
  | 1 | Rename | type the new name and press **OK** |
  | 2 | Copy as new zone | makes a new zone with the same channels, named with " 2" added |
  | 3 | Share zone to... | sends the zone to another radio or a talkgroup ([Sharing a zone](#sharing-a-zone)) |
  | 4 | Delete zone | asks first, with "No, keep it" focused. The zone's channels stay in Channels |

<img src="../ux/screens/160x120i5/zone_options.png" width="200" alt="Zone options">

Moving, adding and removing keep the radio on its channel. Removing the channel you are on moves the radio to the
next channel in the zone. A zone holds a channel once, and the radio refuses a channel past the zone's size ("Zone
full"). A radio whose codeplug has no zones shows one zone, "All channels"; the first change saves it as a real zone.

Deleting the zone you are using moves the radio to the zone that comes after it in the list (or the one before, when
it was last). Dual watch keeps watching a channel from a deleted zone when another zone holds it, and otherwise
stops. A zone marked for roaming loses the mark when it is deleted; the other marks stay on their zones.

## Sharing a zone

You can send a zone, or one channel, to another radio or a talkgroup over DMR. Status: sending one channel works on a
radio; sending a whole zone and receiving are tested only in the host tests so far.

**Send:**

1. Tune a DMR channel. The zone goes out on it.
2. Press **OK**, **4** (Zones). Focus the zone and press **#**. Its channels open.
3. For one channel: press **#** on it and pick **5 Share channel to...**, or pick **Share channel to...** in the
   channel's settings. For the whole zone: pick **Zone options** (the last row), then **3 Share zone to...**.
4. Pick a contact or talkgroup and press **OK**. For a station that isn't a contact, type its ID: "Private ID ..."
   and "TG ..." appear under the contacts. The radio says where it sends: "Sending to ... via 442.375" (on a
   repeater, its output frequency). A banner says "Sent to ..." when it is out.

A zone too big for one send goes in part, and the radio says how much ("Sending 40 of 60 channels"). Scan lists,
group lists and privacy keys are never sent.

**Receive:** **Settings > Connections > Accept zone shares** is **On** at first. Nothing is imported until you
say so. Set it to **Off** to ignore what others send.

<img src="../ux/screens/160x120i5/zone_offer.png" width="200" alt="Zone Share Received: Import, Preview, Reject">

1. A banner says "Zone from ...". It stays until you press **#** to open it or **Back** to hide it. The offer also waits under **Tools > Zones/Chs Received** for 10 minutes. The screen is titled **Zone Share Received**, or **Channel Share Received** for one channel.
2. The offer shows the zone's name, its channels, the sender and how many channels are outside your radio's bands.
3. Pick **Preview** to see the channels, **Import** to add them, or **Reject**.

What an import does:

- The zone is added after your zones. If you have a zone with that name, it gets " 2".
- Only channels your radio can receive come in. Every one is **receive only**: turn transmit on per channel when
  you know you may use it.
- Talkgroups and contacts you already have are used with your names. Missing ones are added.
- The same zone sent again by the same radio updates your copy instead of adding another. It replaces only the
  channels from the earlier import that you left as they were. Channels you added to the zone or changed stay,
  after the new ones.
- A single channel is added to a zone you pick.

At most 6 offers an hour are shown, one at a time. The format is in [zone-share.md](../spec/zone-share.md).

## Every channel

**OK**, **5** (Channels) lists every channel in the codeplug by number and name, whichever zones hold it. Each
row ends with the RX frequency and the talkgroup (DMR) or FM. A long name stays whole and the row shortens the rest:
"TG" goes first, then the frequency. The channel you are on is marked. Type letters to filter the list.

<img src="../ux/screens/160x120i5/channels.png" width="200" alt="Channels: every channel by number">

- **OK** on a channel opens its settings, where you can change them (below).
- **#** in the list goes to the channel: in the current zone if it holds it, otherwise in the first zone that does.
  A channel in no zone says "Not in any zone".
- The first row, **New from current**, starts a new channel from what the radio uses now (below).

## Editing a channel

The channel's page lists every setting: name, mode, RX and TX frequency, power, RX only, then bandwidth, tones,
the CTCSS tail (with a CTCSS transmit tone), VOX and tone burst on FM, or color code, timeslot, TX contact, RX group list, own ID, direct mode, talk permit beeps and talker
alias on DMR, then TX time-out, scan, battery saver and the zones that hold it. The list scrolls.

<img src="../ux/screens/160x120i5/channel.png" width="200" alt="A channel's settings">

Focus a row and press **OK**:

| Row | What OK does |
|---|---|
| Two choices (mode, timeslot, bandwidth, RX only, scan, VOX, tone burst, direct mode, beeps, talker alias, battery saver) | switches to the other one |
| CTCSS tail | goes to the next choice: Off, 180°, 120°, 55 Hz ([CTCSS tail](08-fm.md#ctcss-tail)) |
| Power, RX CTCSS/DCS, TX CTCSS/DCS, color code, TX time-out | opens a picker: turn the knob (or Up / Down) to the value, **OK** keeps it, **Back** cancels. Color code and time-out also take digits |
| RX CTCSS/DCS, TX CTCSS/DCS, typed | type a CTCSS tone with its tenths digit: **8 8 5** is 88.5, **1 3 1 8** is 131.8. Under 60 the digits are whole Hz: **6 7** is 67.0, **1 0 0** is 100.0. Start with **0** for a DCS code: **0 2 3** is D023N. **Back** takes the last digit back. For an inverted DCS code, turn the knob one step: each code's I follows its N (D023N, D023I, D025N) |
| Zones | opens every zone, marked "In" where the channel is. **OK** puts the channel in a zone or takes it out, saved at once. A new channel shows the row once saved |
| RX, TX, own ID | type the digits, **OK** keeps them, **Back** takes the last digit back. Digits outside the radio's bands are refused as you type; above 1 GHz that's nine digits, as in the VFO, with **Tools > RX past bands** On. A new RX moves TX with it, so a repeater keeps its offset. If the new RX is in another band (UHF to VHF), or TX would land outside the band, TX is set to the new RX. A frequency the radio only receives, GHz included, saves as an RX only channel in whatever mode you pick |
| Name | opens text entry (below) |
| TX contact, RX group list | opens the list of contacts or group lists; type letters to find one |

<img src="../ux/screens/160x120i5/channel_power.png" width="200" alt="Picking the power level with the knob">

A changed row is marked until you save. **Hold OK** anywhere on the page to save, or pick the **Save** row. The radio
writes the channel in the background and says "Saved channel 3". **Back** with unsaved changes asks whether to
discard them; the answer starts on "No, keep editing". Saving any channel drops the quick-settings changes on the
channel you are on: the radio reloads it from the codeplug.

The radio won't save a channel without a name, with RX outside its bands, with TX where it can't transmit (set RX only
instead), a DMR channel in the broadcast band or in the air band (on a radio that receives AM there), or a transmitting
DMR channel without a TX contact. It says which. An RX-only DMR channel saves without a contact. Other digital modes
also save without a TX contact, including System Fusion (YSF), D-STAR, and M17.

**Save as new channel** stores the edited copy at the lowest free number and leaves the original as it was.
**Tune to this ch** tunes the channel and **Share channel to...** sends it to another radio ([Sharing a zone](#sharing-a-zone));
save or discard your changes first.

On a build with legacy DES-OFB, use the codeplug editor for a conventional P25 memory channel. In **Radio** →
**Traffic keys**, add **P25 DES-OFB** with its hexadecimal key ID and 16 hexadecimal digits. In the channel
editor select the algorithm and key ID in **Encryption**.
The radio refuses PTT if the programmed DES key is unavailable. Use this mode for legacy interoperability.

**P25 ARC4-40 (ADP)** works the same way with a key of 10 hexadecimal digits. Both radios need the same key and key ID. A
40-bit key gives little protection: use AES-256 where every radio has it. The law in most countries forbids encryption
on amateur frequencies.

On a **P25 trunked** channel, pick the key in the codeplug editor under the channel's **Encryption**: the radio plays the
Phase 1 calls that use that key. If a system's groups use several keys, leave the channel's Encryption off, open its
system and turn on **Play encrypted calls with my keys** instead: the radio then plays each call with the key whose type
and ID it names, from up to 16 P25 keys. Either way the radio only listens there, and encrypted Phase 2 calls stay
silent. Listen only to systems
whose operator gave you the key and permission: in many countries anything else is illegal.

### Text entry

It works like a phone keypad. Keys **2** to **9** type their letters, then the digit, then the letters in the other
case: press **2** once for A, twice for B, four times for 2, five times for a. Press the same key again within a
second for the next character; another key, or a pause, moves on. **1** types punctuation (`. - / , ' & ( ) @ _ ! ?`
and 1), **0** a space, 0, `+`, `#` and `*`. The title shows the mode.

**#** switches the mode: ABC (capitals, the start), then 123 (each key types its digit), then abc (lower case), then
back to ABC. Holding a digit key types the digit in any mode. **Back** deletes the last character (**\*** does too).
**OK** keeps the name. To leave without changing it, press **Back** until the field is empty and once more. Names hold
up to 16 characters.

On a radio without a keypad, Up / Down change the last character, **OK** adds another, and holding **OK** keeps the
name.

<img src="../ux/screens/160x120i5/channel_name.png" width="200" alt="Typing a channel name">

### New channel from current settings

**OK**, **5**, then the first row, **New from current**. It opens an unsaved copy of the channel you are on, with any
quick-settings changes, or of the VFO, at the lowest free channel number. The name gets " 2" added (from the VFO, the
frequency). Change what differs, then hold **OK** to save it. A new channel is in no zone yet: add it to one with **Add channel** in the
zone's list ([Editing a zone](#editing-a-zone)), or use **Copy here** there to make the copy and add it in one step.

## Saving changes to a channel

Change power, squelch, tone, bandwidth, timeslot, color code or mode with quick settings. Then hold **OK** on Home or
in quick settings. The radio writes the channel in the background and shows "Saved to channel". A quick-settings
squelch change is saved as the radio's default squelch, not in the channel. To store a squelch level or always-open
squelch on one channel, use the codeplug editor's channel **Squelch** field.

A save that fails shows "Couldn't save: ..." and the change stays for now only.

## The VFO

The VFO is an FM VFO or, on a radio with DMR, a DMR VFO. It keeps its mode like its frequency. Everything you change in
the VFO (mode, color code, timeslot, talk target) is kept, also when you go to a channel and come back, and after a
restart.

1. **OK**, **4** (Zones). The list opens on the current zone.
2. Move **Up** to the first row, **VFO**, and press **OK**. Home shows the frequency large, and the radio says
   "VFO: type a frequency".

On a radio with a **VFO/MR** key, press it instead: it goes between the channel and the VFO. **Settings > Keys** can
give any side key the same job, "VFO/Channel", on a press or a hold.

<img src="../ux/screens/160x120i5/home_vfo.png" width="200" alt="Home in the VFO">

### Copy a channel to the VFO

To start from a channel, press **\***, **4** ("To VFO") on it. The channel's settings become the VFO's and Home shows
the VFO ("Copied to VFO"). On a radio with a **VFO/MR** key, hold it instead. **Settings > Keys** can give any side
key "Copy to VFO", on a press or a hold.

| Copied | Notes |
|---|---|
| RX and TX frequency | A repeater's offset stays until you step the frequency |
| Mode, bandwidth, power | Power stays "default" if the channel's is |
| Tones (FM) | CTCSS or DCS, RX and TX |
| Color code, timeslot, talk target (DMR) | The talk target is the contact's ID, as a group or private call. A channel with no contact gives what it would send now |

- The VFO gets what is in effect now, so a temporary change you made on the channel (a bandwidth, a power level, a
  talk target) is copied too.
- The channel stays as it was. The VFO keeps the values like its other settings, also after a restart.
- Not copied: the RX group list, the privacy key, roaming, the data and emergency settings, and the squelch level.
  The VFO uses the radio's own values for these.
- A channel the VFO can't hold is refused with a short message and nothing changes: a DMR channel on a radio build
  whose VFO is FM only (or the other way round), or a frequency outside the radio's bands.
- In the VFO the same key says "Already in VFO".

### Typing a frequency

On Home in the VFO, type the frequency digits from the hundreds of MHz down, without a decimal point. The radio shows
what you typed as you go.

| Keys | Frequency |
|---|---|
| **4** **4** **6** **0** **0** **0** | 446.000 MHz |
| **1** **4** **6** **5** **2** | 146.520 MHz |
| **4** **3** **8** **2** **6** **2** **5** | 438.2625 MHz |
| **0** **8** **8** **1** | 88.100 MHz (below 100 MHz, start with **0**) |

- Type at least the three MHz digits, then press **OK** (or **#** where the radio has that key) to tune.
- **Back** deletes the last digit.
- A digit that can't lead to a frequency in the radio's bands is refused, and the radio shows the bands. The bands
  depend on the radio ([Radio reference](23-radios.md)). On a radio with extended receive, a digit past the rated
  bands is refused while **Tools > RX past bands** is Off.
- Up to eight digits (10 Hz), nine for a dPMR446 center (**4 4 6 0 0 3 1 2 5** is 446.003125 MHz) — nine on a radio with receive above 1 GHz, where a ninth digit switches the whole
  entry to four MHz digits: **1 1 2 0 0 0 0 0 0** is 1120.00000 MHz (the first digits read as 112 MHz until the
  ninth lands). Above 1 GHz needs **Tools > RX past bands** On and tunes receive only. After 10 s without a key,
  the entry is dropped.

<img src="../ux/screens/160x120i5/home_vfo_entry.png" width="200" alt="Typing a VFO frequency">

### Stepping

**Up**, **Down** and the channel knob change the VFO frequency by its step. The step is **Settings > Talk > VFO step**. Its
default, **Auto**, follows the width: 25 kHz at 25K (and in AM) and 12.5 kHz at 12.5K. In the broadcast band the step
is always the FM broadcast step, whatever the VFO step. The step is in the status strip.

### Split (repeater offset)

In the VFO, **\***, **5** (**\***, **6** in the DMR VFO) is **TX freq** (the split): TX against RX, "Off" or the offset ("+600k",
"-5M").

<img src="../ux/screens/160x120i5/quick_vfo_split.png" width="200" alt="Typing a TX frequency in TX freq">

- **Up** and **Down** step through the band's usual offsets, at once. **Up** goes +, **Down** goes -, the most common
  first, and stop at the last one:

  | Band | Offsets |
  |---|---|
  | 2 m (below 200 MHz) | 600 kHz, then 1 MHz |
  | 1.25 m (200-300 MHz) | 1.6 MHz |
  | 70 cm (above 300 MHz) | 5 MHz, then 7.6 MHz, then 1.6 MHz |

  On 70 cm, **Up** from Off is +5M, again +7.6M, again +1.6M; **Down** from +5M goes back to Off, then -5M.
- The bottom row says what the keys do ("Up/Dn +/-  0-9 TX freq") and, while you type, shows the whole TX frequency
  so far ("TX 147.02___").
- Any other split (a custom one): type the TX frequency as you type a VFO frequency (**1 4 7 0 0** is 147.000) and
  press **OK**. **Back** takes the last digit back. Any frequency the radio can transmit on is accepted.
- A new RX frequency keeps the offset within the same band. A move to another band (UHF to VHF, say) makes the VFO simplex.
- Monitor stays on its key in the VFO, and privacy is for channels.
- Home shows the TX frequency: on FM after **PTT→**; on DMR in the top row ("TX 147.120"), or as the offset beside the
  power on displays without that row. While you transmit, the large frequency turns red and shows the TX frequency
  (on DMR, the call screen has a "TX" line).

<img src="../ux/screens/160x120i5/home_vfo_dmr_tx.png" width="200" alt="Transmitting from a split DMR VFO">

### Talkaround

Talkaround lets you talk straight to a nearby station on a repeater channel, without the repeater: the radio transmits on
the frequency it receives, the repeater's output. Set a side key to it first: **Settings > Keys**, a key's press or hold,
**Talkaround**.

- Press the key: "Talkaround on". **TA** shows at the top of Home for as long as it is on. Press it again to turn it off.
- Another channel, zone or VFO frequency, a scan or dual watch, and switching the radio off all turn it off. The stored
  channel never changes.
- Your transmit tone, color code, timeslot and power stay the channel's. DMR and P25 go out as direct calls, so the radio
  doesn't try to wake the repeater.
- "Already simplex": the channel has no separate transmit frequency. It also can't be used on trunked and receive only
  channels, or during a scan or dual watch.
- Others hear you on the repeater's output, so listen first and use low power where you can.

### DMR in the VFO

**\***, **4** in the VFO switches it between FM and DMR on the same frequency ("VFO: DMR"), and to P25, NXDN and YSF after DMR on a
radio that runs them ([P25 in the VFO](#p25-in-the-vfo), [NXDN in the VFO](#nxdn-in-the-vfo), [YSF in the VFO](#ysf-in-the-vfo)). In DMR the quick settings are the DMR ones:

| Key | Tile | What it does in the DMR VFO |
|---|---|---|
| **2** | Slot | Switches the timeslot, 1 or 2 |
| **3** | Color | Sets the color code, 0 to 15 (1 at first). Type it or use **Up** and **Down**, then **OK** |
| **8** | Talk to | Picks or types the talk target, a talkgroup or a person. Both **OK** and holding **OK** keep it for the VFO |

<img src="../ux/screens/160x120i5/quick_vfo_dmr.png" width="200" alt="Quick settings in the DMR VFO">

- Pick the color code and timeslot of the repeater or the simplex frequency you use. The radio talks to talkgroup 9 until
  you pick another target, with your own DMR ID.
- The VFO has no listen list. It plays calls to its talk target, all calls and private calls to you. Other talkgroups
  show as "Other TG: not played". To hear everything on the slot, turn on digital monitor.
- Home shows the frequency, the talk target, the timeslot and the color code. Changes here don't show a dot and
  **Back** doesn't undo them.
- The DMR VFO sends data messages and can start an emergency, as a DMR channel does. It sends no talker alias.

<img src="../ux/screens/160x120i5/home_vfo_dmr.png" width="200" alt="Home in the DMR VFO">

### P25 in the VFO

In the VFO, **\***, **4** cycles the supported modes ([feature matrix](../feature-matrix.md)):
FM, DMR, P25, NXDN48, NXDN96 and YSF (plus any other modes enabled in the build). Each VFO keeps its mode and NXDN rate across a restart.

Select **AES** in Quick settings to choose a key already loaded with the CPS. Use **Up/Down** to choose a key ID or **Off**,
then press **OK**. It is on key **3** in P25 and NXDN, and key **5** in DMR. DMR also offers **Default** to use the radio-wide
privacy setting. Selection is saved per VFO and protocol.

- It hears P25 voice calls on network access code 293, to every talkgroup. Encrypted calls require a matching key.
- PTT sends a P25 voice call to talkgroup 1 from your P25 unit ID, or your DMR ID when the codeplug has none.
- Home shows "P25", what PTT calls ("TG 1") and the network access code ("NAC 293"). During a call it shows who calls
  and where ("ID 3101234 > TG 7"), or why the call isn't played ("Encrypted: not played", "Other TG: not played").
  The width tile is available in FM.
- The code, talkgroup and talkaround can be changed only from a computer for now (`rfoundry_debug.py radio p25`), and the
  change lasts until the radio is switched off.

### P25 channels

A P25 channel comes from a codeplug written on a computer ([P25 and NXDN in the editor](04-programming.md#p25-and-nxdn)), a zone shared by another radio, or the VFO: in P25, open
**Channels**, **New channel from current settings** and save it. The channel keeps the network access codes, the
talkgroup (when a contact has that talkgroup; else talkgroup 1) and talkaround. A shared one comes in receive only, as
every shared channel does: turn RX only off in its settings. On a radio without P25 the channel shows as P25 and stays
silent.

- Home shows it as in the VFO. It hears its talkgroup, calls to everyone and calls to your ID, unless the codeplug
  says to hear every call.
- The channel's settings show "P25" as the mode and only the settings P25 uses. Talkaround is On or Auto (on
  when RX and TX are the same frequency).
- **NAC** sets the network access code both ways. Type its hex digits; **Up** and **Down** step the last digit
  through 0-9 and A-F, so for 1A5 type 1, 9, **Up**, 5. F7E receives every NAC. The talk group is **TX contact**, your
  unit ID **Own ID**.
- **OK** on Mode steps to NXDN, then YSF, then FM, then DMR, then back to P25 with its settings as they were, so a slip costs nothing.
  Saving the channel as FM or DMR removes its P25 settings: the radio asks first ("Save as FM?"), and "No, keep editing" is the
  default. **Save as new channel** leaves the P25 channel as it is.
- Scan stops on P25 channels and holds on a call you would hear there. Dual watch takes one as A or B.

### P25 trunked channels

On a radio that runs P25 trunking, a channel can belong to a P25 trunked system. The system
(its control channels, its identity, your unit ID) and its channels (one talkgroup each) come from a codeplug written
on a computer ([P25 and NXDN in the editor](04-programming.md#p25-and-nxdn)). A new system is listen only. The channel's settings show "P25T" as the mode.

| Home says | What the radio is doing |
|---|---|
| Finding system | Trying the system's control channels in turn |
| Control channel | On the control channel, waiting for a call to the channel's talkgroup |
| Following TG 201 | On the voice channel of a call. It goes back to the control channel when the call ends |
| Registering | Transmit is on: registering with the system and joining the talkgroup |
| TG 201 | Registered. PTT asks the system for a voice channel |
| Wait, Queued | PTT is held and the request is with the system. Talk when home shows the transmission |
| Denied, Reg. denied | The system refused the request or the registration |

- A system set to listen only, a channel set to RX only, or one without a unit ID or talkgroup never transmits: PTT
  says "RX only".
- Home shows where the receiver really is: the control channel in use (the system's alternates included) or, during
  a call, "VC" and the voice channel, on the chips row and at the top of the WaveX card. A channel set to receive
  every NAC (F7E) shows the control channel's NAC.
- Calls to other talkgroups are followed only when the channel is set to follow every group of the system. Set it in
  the CPS, or on the radio: open the channel's settings and press **OK** on **Follow every group** (On, Off), then
  **Save**. The radio takes it at once, without leaving the channel.
- Calls to one unit and emergency are not there yet.
- Scan skips these channels and dual watch doesn't take them: a trunked channel follows its system instead. Going to one
  ends dual watch. Back on another channel, turn it on again: it watches the same two channels as before.
- This has run against a test control channel only, not yet on a working system.

**Patched talkgroups.** A dispatcher can join several talkgroups into one (a patch). When one of them is yours, the
radio follows the patch's calls and Home shows your talkgroup. Tested with simulated signals, not yet on a live system.

#### Name in P25 calls

Some P25 radios send the name set in them inside the voice call, eight characters at most (`P25_ALIAS` in the
[feature matrix](../feature-matrix.md)). When the station you hear does, Home shows that name in place of its ID
("N0CALL > TG 7"), in every display style.

- **It takes about a second of the call.** The radio repeats its name about once a second, and it is shown once a whole
  copy has come in without errors. Until then you see the contact's name or the ID. A shorter transmission shows no name.
- It works on conventional and trunked P25 Phase 1 channels, direct and through a repeater. Phase 2 calls and the
  talker alias a trunked system sends are other formats, and are not read.
- A name the caller sends is shown before the one in your contacts, as on DMR. **Settings > Talk & listen > Show talker
  alias** turns it off, together with the DMR talker alias.
- The format is one manufacturer's own, so many radios send no name. Tested with made-up calls, not yet on the air
  with this firmware.

**Sending your name.** On a stored P25 channel, open its settings and set **Talker alias** to On, then hold **OK** to
save. Each call you make on that channel then carries your radio name, the same one DMR sends as talker alias, cut to 8
characters.

- Off by default, on every channel. The VFO and trunked channels never send it, and encrypted calls never carry it.
- Hold PTT for more than about a second: the name goes out about once a second, and a shorter press carries none.
- Characters other than plain ASCII letters, digits and signs are sent as "?".
- In the codeplug it is the channel's talker alias setting for timeslot 1.

#### P25 Phase 2 (receive only, experimental)

Some radios can also listen to P25 Phase 2 (TDMA) trunked systems (`P25_PHASE2` in the
[feature matrix](../feature-matrix.md)). Set one up like any P25 trunked system: an ordinary
**P25 Trunking** system with its control channels, and **P25 Trunking** channels. There is nothing to switch on. The
radio learns the WACN, the system ID and the NAC from the control channel, and your codeplug stays as it is.

- Home shows "P25 P2" as the mode while the radio is on a Phase 2 control channel or follows a Phase 2 call. The rest
  of Home works as on Phase 1: SITE, "VC" and the voice channel, the talkgroup and the caller.
- It is receive only. The radio never transmits on Phase 2: **PTT** says "RX only" there.
- Encrypted calls aren't played.
- Calls to one unit aren't followed on Phase 2, only talkgroup calls.
- Finding a system can take longer than before, because the radio tries each control channel as Phase 1, then as Phase 2.
- It is experimental. It has been tested with simulated signals, not yet on a live Phase 2 system.

Phase 2 receive is the work of lyra XE1POC.

### NXDN in the VFO

On a radio that runs NXDN, NXDN is one of the VFO's modes, after P25 ("VFO: NXDN"). It
is NXDN conventional voice at 9600 bit/s (12.5 kHz) or 4800 bit/s (6.25 kHz), through the radio's DMR voice codec.

- It hears clear voice calls on every radio access number (RAN), to every group. Encrypted calls stay silent.
- PTT sends a voice call to group 1 with RAN 1 at 9600 bit/s, as unit 1 until a computer sets another ID.
- Home shows "NXDN", what PTT calls ("TG 1"), the RAN sent and the rate ("RAN 1 9600"). During a call it shows who
  calls and where, or why the call isn't played. FM's tone and width tiles say "FM only: this is NXDN".
- The rate, the RANs, the unit ID and the group can be changed only from a computer for now
  (`rfoundry_debug.py radio nxdn`), and the change lasts until the radio is switched off.
- Some radios only transmit NXDN or only receive it ([feature matrix](../feature-matrix.md)). One that only receives
  says "This mode: receive only" on PTT.

### NXDN channels

An NXDN channel comes from a codeplug written on a computer ([P25 and NXDN in the editor](04-programming.md#p25-and-nxdn)), a zone shared by another radio, or the VFO: in NXDN,
open **Channels**, **New channel from current settings** and save it. The channel keeps the rate, the RANs, the
squelch and the group (when a contact has that group; else group 1).

- Home shows it as in the VFO. The channel's settings show "NXDN" as the mode.
- **OK** on Mode steps to YSF, then FM, then DMR, then P25, then back to NXDN with its settings as they were. Saving the channel as FM
  or DMR removes its NXDN settings: the radio asks first ("Save as FM?").
- **RAN** (0-63) and **Rate** (9600 or 4800 bit/s) are in the channel's settings, with the group (**TX contact**) and
  your unit ID (**Own ID**, up to 65519). RAN 0 receives every RAN. The squelch can be changed only from a computer.
- Scan stops on NXDN channels and holds on a call you would hear there, at a rate the radio can receive. Dual watch
  takes one as A or B.

### dPMR channels

dPMR is receive only. In a channel's settings, **OK** on Mode steps to **dPMR** after the NXDN rates. Save the channel:
it is RX only and has no tone, power or width rows. The Codeplug Editor makes dPMR channels too. The VFO has no dPMR
mode of its own, but its **AUTO** mode recognizes dPMR. PTT says "This mode: receive only".

For dPMR446, type all nine digits: channel 1 is **446003125**, channel 2 is **446009375**.

### AUTO channels

**AUTO** listens on one frequency, finds out which digital mode is on it and follows it. It is receive only.

- Choose it as a channel's Mode, or with **Quick**, **4** (Mode) in the VFO.
- Home shows AUTO until a signal is identified, then the mode found.
- It recognizes the digital modes the radio's firmware receives, dPMR, and the control channels of DMR Tier III, P25
  and NXDN trunked systems.
- Finding the mode takes a moment, so the start of a call can be lost. Use a channel in the right mode when you know it.
- A zone scan and dual watch leave AUTO channels out.

### TETRA channels

A radio with TETRA receives it in two modes. Both are receive only: PTT says "TETRA: receive only".

| Mode | Use |
|---|---|
| **TETRA TMO** | A carrier of a trunked TETRA network. The radio follows the network's calls |
| **TETRA DMO** | Direct mode between TETRA radios, also through a repeater or a gateway |

- Choose the mode in a channel's settings, or with **Quick**, **4** (Mode) in the VFO. The Codeplug Editor makes TETRA
  channels too.
- Encrypted calls are shown and stay silent. Many networks encrypt every call.
- **Voice needs ETSI's speech tables.** The firmware may not contain them. Without them the radio shows the network, the
  groups and who talks, and says "No sound: no tables". The flasher adds them while it installs: choose the ZIP file
  you downloaded from ETSI. Do it again with each new firmware version.
- A zone scan and dual watch leave TETRA channels out.
- It is experimental: tested with generated signals, not on the air.

**Quick**, **5** on a TETRA channel, or **Tools > TETRA**, opens the receiver's own pages. **OK** there has the search,
the group filter and 16 memories. **#** shows the network's details. **Back** returns to the channel or the VFO.

### YSF in the VFO

On a radio that runs YSF, YSF is one of the VFO's modes, after NXDN ("VFO: YSF"). It
is YSF (C4FM) conventional voice and data, Wide or Narrow deviation, through the radio's DMR voice codec.
Host tested only: it has not been tried on air against a real YSF radio yet.

- It hears voice calls on every DG-ID, to every destination. Data calls are dropped for now.
- Home shows the source call sign when it has been decoded during a YSF reception, including in Large Text.
- By default, PTT sends DN voice to ALL with DG-ID 0 and Narrow deviation, using the configured source call sign.
- Home and **Quick → 4 Mode** show a single **YSF** mode. Home also shows what PTT calls and the DG-ID and data type.
  During a call it shows who calls and where, or why the call isn't played.
- **Quick → 3 DT** cycles **V/D-1**, **DN** and **VW**. VW is offered when full-rate voice is built in.
  V/D-1 and DN automatically use Narrow deviation; VW automatically uses Wide deviation. The channel remains 12.5 kHz.
  The selection stays in RAM until the radio is switched off.
- Some radios only transmit YSF or only receive it ([feature matrix](../feature-matrix.md)). One that only receives
  says "This mode: receive only" on PTT.

### YSF channels

A YSF channel comes from the radio (the VFO: in YSF, open **Channels**, **New channel from current settings** and save it), a zone shared by another radio, or a codeplug written on a computer once the editor offers YSF. The channel keeps the data type, the deviation, the DG-IDs and the destination. The source, downlink and uplink call signs are the radio's own, not the channel's.

- Home shows it as in the VFO. The channel's settings show "YSF Wide" or "YSF Narrow" as the mode.
- **OK** on Mode steps to YSF Narrow, then FM, then DMR, then P25, then NXDN, then back to YSF Wide with its settings as they were. Saving the channel as FM or DMR removes its YSF settings: the radio asks first ("Save as FM?").
- **DG-ID** (0-127), **Data type** (V/D-1, Data FR, DN, VW) and **Destination** (up to 10 characters) are in the channel's settings. DG-ID 0 receives every DG-ID. The call signs the radio sends (source, downlink, uplink) are set only from a computer for now (`rfoundry_debug.py radio ysf`).
- Scan stops on YSF channels and holds on a call you would hear there, at a deviation the radio can receive. Dual watch takes one as A or B.

### WIRES-X

On a YSF channel or the YSF VFO, **Quick** then **9** (WX) opens WIRES-X. A side key can open it too
(**Settings › Keys**, "WIRES-X"). It talks to a WIRES-X node: a hotspot running YSFGateway (Pi-Star, WPSD) or a Yaesu
node that offers WIRES-X by radio.

| Row | What it does |
|---|---|
| Find node | Asks which node answers and which room it is linked to |
| Connect by ID | **OK**, type the 5-digit room ID, **OK** |
| A favorite room | Connects to it (the list comes from the Codeplug Editor's WIRES-X tab) |
| Disconnect | Asks the node to drop the room |
| Status, Node, Room | The node's answer |

Each command is one short transmission. Wait for the node's answer before you talk. "No reply" after about 6 s: check
the radio's YSF call sign, the frequencies and the deviation. For a hotspot, use its frequencies, data type DN,
destination ALL and DG-ID 00 to start. Set the channel's deviation to match the hotspot's MMDVMHost `LowDeviation`
(0: Wide, 1: Narrow). Use Wide for WIRES-X: commercial nodes and radios do. End a scan or dual
watch first. "Heard, not read" means the node answered but the signal was too poor to read; "No reply" means nothing
came. Set the radio's YSF call sign before you talk: the voice then names your radio as other makes' radios do, which
a node may need to pass it to the room.

### M17 text with voice

On M17 channels the radio sends a short status text with every voice transmission, and shows the text other stations
send with theirs (M17 "META" text).

- **Your text.** Set it in **Settings > My radio > M17 text**: up to 52 characters, typed as a message (ABC/123/abc).
  It is saved in the codeplug and goes out with your M17 voice from the next channel change on. Leave it empty to
  send none. Accented letters are sent without their accents.
- **Their text.** While a station calls, Home shows its text under the caller: in place of the destination on the
  WaveX Home, in place of "CAN n" on the classic Home. Afterwards the WaveX status card shows the last caller with
  their text ("N0CALL: Buffalo NY"). A long text arrives over a second or so (one 13-character block every 240 ms);
  a station that joins late still gets all of it. The radio keeps the texts of the last four stations heard until it
  turns off.
- Other M17 META contents (a position, an extended callsign) are ignored.

### Leaving the VFO

Press **OK**, **4**, then **OK** on the VFO row again ("Back to channels"). Or pick a zone or channel. A **VFO/MR** key
or a side key set to "VFO/Channel" goes back to the channel you came from.

## Air band and FM broadcast

Some radios also receive the aircraft band in AM and FM broadcast stations ([Radio reference](23-radios.md)). There is
no mode to pick and no menu: the frequency decides.

| Tune to | You hear |
|---|---|
| 108 to 137 MHz | Air band, in AM. Home shows "Air Band AM" and the squelch level, and "AM" in place of "FM" |
| The broadcast band (65 to 108 MHz on most receivers) | FM broadcast, on the radio's broadcast receiver. Home shows "Broadcast FM" |

Tune there in the VFO (type **1** **1** **8** **1**, or **0** **8** **8** **1**, and press **OK**). A DMR VFO switches
to FM there and stays FM; DMR can't be picked in these bands. To keep a station, use **New from current** in the channel
list (or type the RX frequency in the channel editor): the channel becomes RX only, ready to save. Its Mode reads AM in
the air band and FM in the broadcast band, and OK on it doesn't switch to DMR; the tone rows are hidden. A channel
programmed on the frequency in the codeplug works too, even one stored as DMR. Both bands are receive only: PTT shows
"Air band: receive only" or "Broadcast: receive only" and the radio doesn't transmit. Sub-audio tones are ignored.

In the Codeplug Editor, a channel whose RX frequency is in one of these bands is set to **RX Only** when you type the
frequency, its TX frequency follows RX, and its mode shows as "AM (air band)" or "FM broadcast". The Problems list warns about a channel there that
isn't RX Only or is DMR.

In the air band the squelch works as on any FM channel. A broadcast station plays whatever the squelch level, so a
fading station isn't cut, and the screen shows it is receiving. The green LED stays off. With the VFO tuned to the
broadcast band, **Tools > Scan** searches for stations using the broadcast step. The receiver stays quiet between
stations and uses the squelch threshold to stop at a station.

In the broadcast band the knob and **Up** / **Down** step 200 kHz, landing on the odd tenths (88.1, 88.3 ... 107.9)
where stations are in the Americas. For 100 kHz steps set **Settings > Talk & listen > FM broadcast step** to 100 kHz.
Either way you can type any frequency, 90.2 for example. In the air band **Auto** steps 25 kHz; set the VFO step to
8.33 kHz for the narrow channels.

## Channels the radio can't use

Channels outside the radio's bands don't transmit ("Outside ..."). Receive-only channels show "RX only" as the talk
target.

### Priority watch during a zone scan

Open a zone, open the channel's actions, and select **Set priority**. Start a zone scan from any channel in that zone.
The radio checks the saved channel first and again after every two ordinary stops. During another call it briefly
retunes every two seconds. If the priority channel passes its usual receive filters, the scanner stays through the
call and reply delay. A quiet check returns to the interrupted channel. A single receiver can briefly interrupt
audio or miss a short transmission between checks. Select **Clear priority** on the same channel to disable it.
