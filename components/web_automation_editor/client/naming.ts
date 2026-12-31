// Where the device stores an automation: one file per name, so two names that
// reduce to one key cannot coexist. Mirrors name_key_ in
// automations/automation_storage.cpp — the firmware is the authority, this is what
// lets a client say so before the round trip.

import { foldCase } from '../../case_fold/client/caseFold'

/// The key the device stores an automation under: the name case folded as the
/// firmware folds it (caseFold.ts), ASCII alphanumerics kept, space/-/_ folded to one
/// underscore, other ASCII dropped, non-ASCII kept. A key too long for a file name is
/// cut on the device, but two names collide only when their whole keys do.
export function storageKey(name: string): string {
  const folded = Array.from(foldCase(name))
    .map((c) =>
      (c.codePointAt(0) ?? 0) >= 0x80
        ? c
        : /[a-zA-Z0-9]/.test(c)
          ? c.toLowerCase()
          : ' -_'.includes(c)
            ? '_'
            : ''
    )
    .join('')
  return folded.replace(/_+/g, '_').replace(/^_+|_+$/g, '') || 'automation'
}

/// Whether `name` would land in a file another automation already owns. `id` is
/// the automation being saved (0 for a new one), which never blocks itself.
export function isNameTaken(
  name: string,
  id: number,
  existing: ReadonlyArray<{ id: number; name: string }>
): boolean {
  const wanted = storageKey(name)
  return existing.some((a) => a.id !== id && storageKey(a.name) === wanted)
}

/// automations' NAME_MAX_LENGTH: the most characters a name may have, as /schema's
/// name_max_length says.
export const NAME_MAX_LENGTH = 48

/// Whether `name` is at most NAME_MAX_LENGTH characters, counted as the device counts them: by
/// code point. Mirrors AutomationStorage::name_fits, which the device asks of a body first, and of
/// a name the rule already has.
export function nameFits(name: string): boolean {
  return [...name].length <= NAME_MAX_LENGTH
}

/// Why the device refuses `name`, in its words; '' when it takes it. Mirrors
/// AutomationStorage::check_name and its order: any script, at most NAME_MAX_LENGTH characters,
/// no C0, DEL or C1 character. A string holds no bytes that are not UTF-8; a lone surrogate,
/// which JSON would carry garbled, stands in for them.
export function nameProblem(name: string): string {
  const codes = [...name].map((ch) => ch.codePointAt(0) ?? 0)
  if (codes.some((c) => c >= 0xd800 && c <= 0xdfff)) return 'Name is not valid UTF-8'
  if (!nameFits(name)) return `Name is longer than ${NAME_MAX_LENGTH} characters`
  if (codes.some((c) => c < 0x20 || (c >= 0x7f && c <= 0x9f))) return 'Name cannot contain control characters'
  return ''
}
