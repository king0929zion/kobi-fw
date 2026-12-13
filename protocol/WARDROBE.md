# Custom wardrobe (Kobi LAN protocol v1)
Discover this feature via authenticated `GET /api/v1/capabilities`:
`features.wardrobe: true`. The optional `features.wardrobeRev: true` advertises revision-aware edits. All operations use the existing paired-device
Authorization bearer over the device's LAN API. They are not available to the
internal AI tool route. This is the board owner's shared wardrobe, not a separate
account space for each paired phone. Any still-paired phone can see/edit it.
Responses request no caching. Use on a trusted LAN; no new transport
encryption is added in this change.

| Method | Path | Request | Success (200) |
| --- | --- | --- | --- |
| GET | `/api/v1/wardrobe` | — | List |
| GET | `/api/v1/wardrobe/items/{slot}` | — | Item, including bitmap |
| PUT | `/api/v1/wardrobe/items/{slot}` | Item, including bitmap | List |
| DELETE | `/api/v1/wardrobe/items/{slot}` | — | List |
| PUT | `/api/v1/wardrobe/active` | `{"slot":0}` or `{"slot":null}` | List |

Slot IDs are integers 0–5 and are stable. List:
`{"rev":7,"active":0,"items":[{"slot":0,"name":"小叶子","x":0,"y":-55,"width":82,"rotation":0}]}`.
When no custom item is active, `active` is null and Kobi displays the previously
selected built-in decoration. Upload stores/overwrites a slot without activating
it. Deleting the active slot atomically removes it from the list and restores
the built-in. Choosing a built-in on the board likewise takes off the custom
accessory without deleting it. The renders use one accessory at a time.

A GET item has precisely `name`, `x`, `y`, `width`, `rotation`, and `bitmap`.
Names allow 1–24 nonblank Unicode scalars, ≤96 UTF-8 bytes. Transform values
are integers in local Kobi body units (used by the original artwork, Y down).
The bitmap center is the anchor. Width is the side of a square, rotation is
clockwise. Bounds: X −110…110, Y −125…110, width 12…160, rotation −180…180.
A bitmap is standard Base64 with 16,384 characters and no line wrapping or
padding. Its 12,288 decoded bytes are 4,096 little-endian RGB565 pixels in row
order, followed by 4,096 alpha bytes in the same order. The UI composites the
sticker over the body and below the original eyes using the body transform.

Invalid payloads return 400; absent/invalid slots return 404. Storage writes
that cannot complete return 507 without changing the previous selection. The
device stores only the processed bitmap and placement, not the original photo
or metadata. Up to six items are durable on the board's data partition. They
survive an ordinary reboot/firmware update, but not a factory reset. This
revision does not add the collection to the general-purpose backup export;
an App can separately export all six items via the authenticated endpoints.

## Protect edits from competing phones
When the device advertises `wardrobeRev`, the list and successful mutation
responses include a persistent integer `rev` (1 through 2,147,483,647). Keep
the revision the user actually started editing from. Send it as optional
`"ifRev":7` on the item PUT or the active PUT, or as `?ifRev=7` on item DELETE.
A stale revision gets HTTP 409, `error.code: "conflict"`, and fresh list state
under `current`; it never changes data, files or active selection. Refresh
the list and let the user re-evaluate the draft instead of automatically
retrying it with the new revision.

Every committed change advances the revision, including taking off a custom
sticker locally. Selecting the already active slot is a no-op, not a commit.
Old clients omitting the precondition continue to work. Slot bitmaps and prior
selection are retained when upgrading from the KWD1 catalog (before revisions).
The revision is in the same atomic catalog as the slot assignments. During a
recoverable interrupted write the firmware may skip revision values to avoid
reusing them. If the authoritative metadata is unexpectedly lost or corrupt,
the firmware displays the built-in selection and refuses further wardrobe
operations rather than issuing potentially stale revisions.
