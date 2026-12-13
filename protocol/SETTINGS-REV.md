# Conditional settings writes

Paired clients can discover features.settingsRev in GET /api/v1/capabilities.
Read the settings and revision together via GET /api/v1/settings (or a group).
The revision belongs to the displayed snapshot, not to a later refresh performed
while a person is confirming an edit.

Use PATCH /api/v1/settings?ifRev=42 (or the corresponding group path). The usual
JSON body is unchanged. In the same device dispatch as the settings mutation,
the board advances its snapshot for any pending local edit and compares the
supplied positive decimal revision to the current revision. A mismatch returns
HTTP 409 with error.code=settings_conflict and error.currentRev. It does not
apply the patch or overwrite the device edit. The rev used for success is in the
usual full settings response.

A client should show the fresh board settings and let the person choose again
after a conflict, not attach a fresh revision to an old debounced edit. This is
a global revision, so even a change to an unrelated setting can be a conflict.
A malformed or repeated ifRev is 400. Previous clients that don't send this
optional parameter are still supported; their changes still invalidate stale
conditional writes. No signing, pairing key, or provider secret is included.
