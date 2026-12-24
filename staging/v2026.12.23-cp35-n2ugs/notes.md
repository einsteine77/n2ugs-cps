WIRES-X room control, reworked after a user's test: voice worked through his local Fusion repeater, but the WIRES-X node never answered.

- WIRES-X requests now carry everything a commercial radio sends. Before, repeater nodes didn't answer Find node or a room connection. Still experimental: not confirmed on a real node yet.
- Answers from repeater nodes are read too, and the radio waits 8 seconds for them (was 6).
- The WIRES-X status tells "No reply" (nothing came back) from "Heard, not read" (the node answered, but the signal couldn't be read).
- WIRES-X warns when the channel is Narrow.

For WIRES-X, set the YSF channel's Deviation to Wide in the Codeplug editor, and turn off scan and dual watch. Please tell us on Discord how your node answers.

Install with Update at https://www.flashmydm32.com/flash/ — your channels stay. The AMBE codec is never included.
