# Rive Unreal plugin architecture

How the plugin is put together, and why the less obvious parts work the way
they do. Code comments stay short and point here; this is where the detail
lives.

Sections marked TODO are placeholders for parts of the plugin this document
doesn't cover yet.

## Modules

TODO: what each module owns and how they depend on each other.

| Module | Role |
|---|---|
| `Rive` | Runtime: files, artboards, state machines, view models, the UMG widget |
| `RiveRenderer` | Rendering on RHI, and the command builder that talks to the command server |
| `RiveShaders` | Shader types and registration |
| `RiveEditor` | Asset import, factories, details customizations |
| `RiveEditorNodes` | Blueprint nodes for artboards and view models |
| `RiveStats` | Stat groups |

## Threading and the command server

The Rive runtime runs behind a command server. Game-thread code never touches
a `rive::StateMachineInstance` directly: it sends work to the server through
`FRiveCommandBuilder` (`RiveRenderer/Public/RiveCommandBuilder.h`), and the
server runs it on the render thread.

There are three ways to send work, and the choice matters for both ordering
and cost:

| Call | When it runs | Cost on the game thread |
|---|---|---|
| `RunOnce` | Buffered, sent with the rest of the frame's commands in `Execute` | None beyond adding to an array |
| `RunOnceImmediate` | Queued on the command queue straight away, in order with other queue commands | One uncontended lock |
| `RunOnServerAndWait` (`RiveStateMachine.cpp`) | Queued immediately, then the game thread blocks until the render thread has processed it, with a 100 ms timeout | A game/render sync point: the game thread can stall until the render thread catches up, which may be most of a frame |

Rules of thumb:

- Anything that must stay in order with an immediate call (another focus
  call, a gamepad batch, a pointer event) uses `RunOnceImmediate`. Mixing
  `RunOnce` and `RunOnceImmediate` for related work lets a buffered command
  run after a later immediate one.
- Avoid `RunOnServerAndWait` on paths that run per frame or per auto-repeat.
  When the game thread needs an answer, prefer a cached value written by the
  server (see [Focus state cache](#focus-state-cache)) or a result posted
  back to the game thread (see [Navigation](#navigation)).

TODO: draw commands, the render target updater, and how `Execute` is driven.

## Destination alpha

Every blend mode other than srcOver reads the destination's alpha as well as
its color. A destination with alpha 0 counts as empty, so the blend returns
the source color unchanged.

The desktop tonemapper leaves scene alpha at 0 (`PostProcessTonemap.usf`
only writes it with alpha-channel post-processing on). In a standalone game
(packaged, or `-game`) the viewport renders straight into the window's
backbuffer, so that 0 is what a Rive widget finds under it. In PIE the
viewport renders offscreen and `SViewport` composites it with
`IgnoreTextureAlpha`, which writes alpha 1, so the same widget blends
correctly there. Slate itself never reads destination alpha, and nothing
presents it.

So a window backbuffer's alpha is treated as opaque. `FRiveRendererDrawElement`
sets `SetNeedsAlphaStamp` on its render target when Slate's output texture is
`Presentable`. When a flush preserves the target and uses an advanced blend,
`RenderContextRHIImpl::flush` writes alpha 1 into the target over
`renderTargetUpdateBounds` (`AddAlphaStampPass`, the engine's
`DrawClearQuadAlpha`) before anything reads it. That covers every interlock
mode, whether it reads the target in place or through a copy.

Two kinds of target are left alone:

- A window with `EWindowTransparency::PerPixel` presents its alpha to the
  desktop, so stamping it would make the area under the widget opaque.
- Any target that isn't `Presentable` (a widget component's render target, a
  retainer box). There, alpha is real coverage that something else will
  composite.

## Input

### Pointer

TODO: hit testing, fit and alignment mapping, button masks.

The press and release round trips (`PointerDown`, `PointerUp`) still use
`RunOnServerAndWait`, so the widget can build an honest `FReply` from whether
something in the artboard took the press.

### Keyboard and text

TODO.

`KeyInput` and `TextInput` reach the focused node and its ancestors, and also
wait on the server for whether anything handled them.

### Gamepad

`URiveWidget` turns Unreal gamepad keys and analog values into the runtime's
W3C standard gamepad batches (`FRiveStateMachine::GamepadInput`):

- Buttons map to W3C button slots 0 to 15, except the triggers (6 and 7),
  which come from the trigger axes below. Unreal has no standard key for the
  home button (16).
- Sticks map to axes 0 to 3, with Y negated: Unreal reads positive up, W3C
  positive down.
- Triggers come from the trigger axes and fill both their button slot (as
  pressure) and axes 4 and 5. The digital trigger keys are ignored so a press
  isn't reported twice.
- The first event from a device announces it with a `connected` record, and
  values that haven't changed aren't sent again.
- Batches are fire and forget, sent with `RunOnceImmediate` so a press keeps
  its order with focus moves.

Gamepad events reach state machine listeners by bubbling up from the focused
node, and reach every script with a gamepad handler regardless of focus.

The runtime doesn't report whether a listener took a gamepad event, so
`URiveWidget` marks a button press handled when the artboard has focus, and
leaves it unhandled otherwise so the game can use it (B backing out of a
screen, for example). Navigation keys are always left unhandled, so Slate can
turn them into navigation.

When the widget loses focus it releases every held button and recentres the
sticks (`ReleaseGamepads`). The release of a held button goes to whatever
took focus, often the very press that moved it, so without this the artboard
would keep the button down.

## Focus

### Slate focus and Rive focus

There are two layers of focus:

- **Slate focus** decides which widget receives key, gamepad and navigation
  events. A `URiveWidget` takes it from a press on something in the artboard,
  from UMG navigation arriving, or from `SetFocus`.
- **Rive focus** is the artboard's own: which node inside it is focused.
  Keyboard and gamepad listeners only hear events through a focused node.

The widget keeps the two in step:

- Losing Slate focus clears Rive focus (`NativeOnFocusLost`), so a text input
  stops its caret.
- Gaining Slate focus enters the artboard's focus tree at its first stop
  (`NativeOnFocusReceived`), so listeners work whichever way the widget got
  focus back. A press that hit a node still wins: its focus request applies on
  the next advance, after the entry.
- Swapping the artboard while the widget holds focus (`SetArtboard`,
  `SetRiveDescriptor`) enters the new artboard the same way, because no Slate
  focus change happens to trigger it. The new state machine is created on the
  command queue before the entry is sent, so the entry lands on it.

`URiveWidget` defaults to `Visible` rather than UMG's `SelfHitTestInvisible`.
Slate only puts hit-test-visible widgets in its hittest grid, and the grid is
where navigation looks for the next widget to focus, so without this a pad
could leave the artboard but never return.

### Focus state cache

`FRiveStateMachine::HasFocus` reads an atomic rather than asking the server,
so it never waits. The server-side focus calls (`FocusFirst`, `ClearFocus`,
`MoveFocus`) write it, and a `RunOnce` after each advance refreshes it,
because listeners apply their focus changes (a press focusing a node, a
traversal action) during the advance, not when the event arrives.

The cache can be a frame behind, so one press can be judged against the
previous frame's focus.

Decisions that must not be wrong stay on the server. `NativeOnFocusReceived`
calls `FocusFirst` without asking `HasFocus` first, and `FocusFirst` does
nothing when something is already focused. Asking the cache first would miss a
`ClearFocus` queued earlier in the same frame, skip entry, and leave the
widget with nothing focused once that clear ran.

### Tab running off the end

Running off either end of the tab order clears Rive focus before the move
reports failure. If Slate then has nowhere to send focus (no neighbour, or a
Stop rule), the widget keeps Slate focus with nothing focused inside it:
listeners go quiet and every later move is refused.

`MoveFocusOnServer` remembers the focused node before a Next or Previous move
and puts it back if the move fails and leaves nothing focused. If Slate does
move on, `NativeOnFocusLost` clears it as usual. The node hears a blur and
then a focus on the same advance, so a file that animates on focus may replay
that animation at a Tab edge.

### Navigation

Arrows, Tab, the d-pad and the left stick (by default; Slate's navigation
config decides which keys and axes navigate) arrive at
`URiveWidget::NativeOnNavigation` once the key or stick event is left
unhandled. They move focus inside the artboard first, using the runtime's
`focusLeft`, `focusRight`, `focusUp`, `focusDown`, `focusNext` and
`focusPrevious`, and the widget leaves for a UMG neighbour only when the
artboard has nothing further that way.

#### Why navigation is deferred

Slate wants the answer, move inside or leave, as `NativeOnNavigation`'s
return value. Only the command server knows it, and asking synchronously
(`RunOnServerAndWait`) stalls the game thread until the render thread catches
up: a game/render sync point on every navigation event, including each
auto-repeat while the d-pad or stick is held.

So the answer is not waited for:

1. `NativeOnNavigation` sends the move to the artboard without waiting and
   returns `FNavigationReply::Stop()`. Slate keeps focus on the widget for
   now. Stop is what any widget answering Stop already causes: no
   destination, no move.
2. The command server makes the move and posts the result back to the game
   thread (`FRiveStateMachine::MoveFocus`).
3. If the artboard moved, there is nothing more to do. If it had nowhere to
   go, `URiveWidget::FinishNavigation` replays the original navigation
   through `FSlateApplication::ProcessReply`, the same entry point the key
   press itself went through (`SWidget::OnKeyDown` returns a reply carrying
   the navigation). Slate then walks the focus path from the widget up,
   calling `OnNavigation` on each widget, and acts on the first reply that
   isn't Escape. During that replay, `bReplayingNavigation` makes
   `NativeOnNavigation` answer with the widget's own UMG rules
   (`InDefaultReply`) instead of asking the artboard again.

#### Why replay rather than search

Replaying through Slate is what keeps normal Slate behaviour. All of these
apply exactly as if the widget had escaped at once:

- the Navigation rules set on the Rive widget in the designer (Explicit,
  Wrap, Stop, Custom);
- rules and `OnNavigation` overrides on parent widgets;
- CommonUI routing and viewport handling;
- the `Slate.NavigationDebugging` view.

`FSlateApplication::NavigateFromWidget` would be simpler, but it searches
with an Escape rule from every level and skips all of that.

Leaving happens a frame or two after the press, once the server has run the
move.

#### What the replay guards against

The world can change while the answer is in flight, so `FinishNavigation`
checks for:

- **Focus having moved on.** `ProcessReply` navigates from the user's current
  focus, not from a path passed in, so a replay after the player clicked or
  navigated elsewhere would move focus from the wrong widget. The replay only
  happens while the widget still holds that user's focus.
- **Repeats stacking up.** A held d-pad sends the next navigation before the
  last answer arrives. At an edge every one of them fails, and replaying each
  would jump past several widgets. Only the answer to the latest navigation
  (`NavigationSequence`) can replay.
- **The widget going away.** The server callback holds a weak pointer.
- **Who and how.** The user index and the navigation genesis are replayed as
  they arrived. Slate treats controller navigation differently from keyboard
  (`GSlateEnableGamepadEditorNavigation`, for one).
- **Re-entry.** The replay calls back into `NativeOnNavigation`
  synchronously. `bReplayingNavigation` is scoped to exactly that call.

`HasFocus` is a cache, so in the frame focus arrives it can still say nothing
is focused, and a navigation then leaves at once without trying the artboard.
That costs at most one press.

## View models

TODO: schemas, generated classes, regeneration on reimport.

### View model migration

Before schemas, each view model was a generated Blueprint at
`/Game/__RiveGenerated__/<File>/<ViewModel>`, with enums beside it as
`E<Enum>`. `URiveFile::GeneratedClassMap` still lists them for files
imported that way. "Convert View Models to Schemas" on a `.riv` asset moves
such a file to schemas (`FRiveViewModelMigration`,
`SRiveViewModelMigrationDialog`). Nothing converts on its own: the user picks
the files and sees the plan first. Reimporting a file that still has legacy
classes regenerates its legacy Blueprints even with schemas on, because
schema classes beside them would have no redirects from the Blueprints that
use the legacy ones.

Generation, including reimport, keeps each schema where the file's
registered schema already is, and each enum where those schemas' enum is.
Without that, a reimport would regenerate renamed or moved schemas at the
default path. An enum no schema uses has no record of its path, so it goes
back to the default.

Rive enum names are case-sensitive, but Unreal package and object names and
`FString` map keys are not. A schema keeps its enums in an array searched
case-sensitively (`URiveViewModelSchema::FindEnum`), the same way it keeps
property names, and generation passes enums around in `TRiveNameMap`, a
`TMap` with case-sensitive key functions. That can't be the schema's own
storage, because UHT doesn't reflect a map with custom key functions. New
enum packages are named after the enums that already have one, and a name
that matches a taken package apart from case gets a `_1`, `_2` suffix, so
`Mode` and `mode` become `E<File>_Mode` and `E<File>_mode_1`.

A property names its enum only by name, and Rive exporters before #15891
wrote built-in (system) enums with no name. One nameless enum is still
unambiguous, so it generates as `E<File>_`. With two or more, nothing tells
their properties apart, so generation skips every nameless enum, warns once
per file, and leaves their properties out of the class. Re-exporting the
file gives the enums their names.

The plan lists:

- each legacy class with the schema package it becomes;
- each legacy enum with its new enum;
- any property whose Unreal name changes;
- the assets that reference the legacy packages, and the "Call `<trigger>`"
  nodes among them;
- the `[CoreRedirects]` lines that will be written.

To build that list, the plan loads every referencing package.

Converting first does everything that can fail, so a failure leaves the
project untouched. Unreal has no transaction that covers files on disk, so
the order is the only protection, and source control is the rollback.

- It checks the plan and refuses to run during Play In Editor.
- It checks out, or makes writable, every existing package it will save:
  the files, the referencing assets, and any schemas it reuses.
- It checks out, or makes writable, the ini file the redirects go in. The
  redirects themselves are written only after the save (see step 3).

Then it does three things.

1. **Generates the schemas** the same way a normal import does. The dialog
   picks a folder per file and an asset name per schema and enum. They
   default to the file's folder and the names an import would use. Changing
   either updates the plan and the redirect lines. Convert stays disabled
   while a name is invalid, two items share a path, or another asset is in
   the way.
2. **Fixes what is loaded.** `FRiveViewModelSchemaGeneration::ReplaceTypes`
   points every loaded object at the new classes and enums: Blueprint
   nodes, pin types, variables, and the class default objects. It replaces
   live view models the same way regeneration does, then recompiles the
   dependent Blueprints. Objects inside the legacy packages are left alone,
   so the old Blueprints stay valid while they exist.
3. **Fixes what is on disk.** It registers the redirects for the current
   session, so assets that were not loaded or not resaved still load, and
   writes them to the project's `DefaultEngine.ini` once the save has
   succeeded. A failed save writes nothing, so after a restart without
   saving, the project still has its legacy classes. It saves every changed
   package in one `FEditorFileUtils::PromptForCheckoutAndSave` call. That is
   the editor's own save path, so new schemas are added to source control
   when "Add New Files when Modified" is on. Generation saves through it
   too, except when the editor is unattended (`-unattended`, or any
   automation test). There `PromptForCheckoutAndSave` cancels any save not
   already checked out, so generation uses
   `UEditorLoadingAndSavingUtils::SavePackages`, which checks out and saves
   without a dialog. If a save fails, the assets stay converted in memory and the
   notification names them. With Delete chosen, the legacy assets are then
   kept rather than deleted, so nothing is lost while the new assets exist
   only in memory; Clean Legacy Classes removes them once they are saved.
   For each class the redirects are:
   - a `ClassRedirects` entry with `OverrideClassName` set to
     `RiveViewModelClass`. Without the override, the linker rejects the
     import, because it expects a `BlueprintGeneratedClass`.
   - an `ObjectRedirects` entry for the class itself, for soft references
     such as the file's own `TSoftClassPtr` to its legacy classes. A soft
     path only looks up object and package redirects
     (`FSoftObjectPath::FixupCoreRedirects`), never class redirects.
   - an `ObjectRedirects` entry for the default object. The default object
     sits beside the class rather than inside it, so the class redirect
     does not move it.
   - a `PropertyRedirects` entry for each renamed property.

   Each enum gets an `EnumRedirects` entry, and an `ObjectRedirects` entry
   for soft references. Enumerator short names are the Rive value names in
   both layouts, so stored enum values carry over without value redirects.

`PackageRedirects` are written only for legacy assets that have actually
been deleted, after the delete. A Blueprint keeps a package-level import of
each package it uses, and without the redirect, a deleted legacy package
shows up as a load error. While the legacy assets are kept, a package
redirect would make them impossible to open.

A package redirect keeps the object's name, and every legacy asset is
renamed, so on its own it would send `Hud.Hud_C` to a `Hud_C` in the new
package that doesn't exist. The full-path object, class and enum redirects
outrank it, because `FCoreRedirects` applies the closest match.

Kept assets are removed later with "Clean Legacy Classes" on the file, and
the dialog says so when Keep is chosen. It asks for confirmation, deletes
the assets, then writes the package redirects for the ones that are gone
(`FRiveViewModelMigration::DeleteLegacyAssets`). It finds them through the
redirects themselves: `FCoreRedirects::FindPreviousNames` on each schema
class and enum gives the legacy names, and those still on disk are the
leftovers. That works wherever the legacy assets were generated. The menu
entry only appears while a selected file has leftovers. For an unloaded
file, `HasConvertedLegacyAssets` asks the same question through the asset
registry, so opening the menu loads nothing. A leftover whose package is
already redirected, for example because a teammate's ini arrived before
its deletion did, cannot load, and nothing can reference it, so its file
is deleted directly.

The redirects also make a later legacy import of a converted file
useless: the class redirects detach the new Blueprints from the file, and
package redirects make them impossible to load. So with
`Rive.ViewModels.UseLegacyBlueprints` on, the factory refuses to import or
reimport a file whose `__RiveGenerated__` folder is already redirected
(`FRiveViewModelMigration::IsFolderRedirected`). It checks before creating
the asset, because the view model names only arrive asynchronously after
the factory has returned; a refused import creates nothing and a refused
reimport leaves the asset as it was. `FCoreRedirects` can't be asked about a
folder, so the check loads the Engine config hierarchy from disk with
`FConfigCacheIni::LoadLocalIniFile`, which parses every layer and drops
comments, and matches each `[CoreRedirects]` `OldName` against the folder.
`GConfig` can't be used: `FCoreRedirects::ReadRedirectsFromIni` removes the
section once it has registered the redirects at startup. Reading from disk
also sees redirects a conversion wrote earlier in the session. As a
backstop for other callers, `GenerateForFile` refuses when any class, enum
or package it would write is already redirected, and names the redirects
in the log.

Delete uses `ObjectTools::ForceDeleteObjects`. After `ReplaceTypes`, any
reference left in memory is stale. `DeleteObjects` would sometimes refuse
because of them, depending on what garbage collection had cleared.

Triggers are not converted. Legacy triggers were Blueprint event dispatchers
that a "Call" node could fire. Schema triggers are assignable but not
callable, and are fired with their `Fire <trigger>` function. Bind and
Assign nodes keep working, because both use the same one-parameter
signature. Call nodes fail to compile and are reported for the user to
replace.

Tests: `RiveMigrate.*` in `RiveViewModelMigrationTests.cpp` runs as four
editor processes: Save, then FailedSave, then Load, then ConfigOnly.
FailedSave converts with Delete and a save forced to fail
(`FOptions::bFailSaveForTests`, compiled only with
`WITH_DEV_AUTOMATION_TESTS`), and checks that nothing was written or
deleted, so Load still finds what Save left. Load converts with Keep,
then removes the kept assets the way the cleanup command does. ConfigOnly
loads a never-resaved Blueprint with the legacy assets deleted, using only
the written ini, and checks that soft paths to the legacy class and enum
resolve to the new ones.

### Moving and renaming assets

Some generated objects sit beside their asset in its package rather than
inside it: a `.riv`'s `EViewModelEnum_<file>` and `EArtboardEnum_<file>`,
which the Make View Model and Make Artboard nodes type their pins with, and
a schema's `<schema>_C` class. When an asset is moved, Unreal renames only
the asset into the new package and leaves a redirector named after it, so
these objects would stay behind and every saved reference to them would
break. `URiveFile::Rename` and `URiveViewModelSchema::Rename` move them
along, renamed to match, the way `UBlueprint::Rename` moves its generated
classes; each rename leaves its own redirector (`RiveUtils::
RenamePackageSibling`). Anything new created with the package as its outer
needs the same treatment. The nodes also retype their pins from the
selected file's current enums when rebuilt, so they recover even if a
reference has already broken.

Tests: `RiveMove.*` in `RiveAssetMoveTests.cpp` runs as two editor
processes. Save moves a file and renames a schema without resaving the
Blueprint that uses them; Load finds both through the redirectors.

## Asset editor

### Preview view model

The preview binds the artboard's default view model unless the View Model
tab picked another for that artboard: any of the file's view models, or none
(`FRiveFileEditor::PreviewViewModelByArtboard`, for the editor session
only). Game code can bind any view model to any artboard, and this lets the
preview test that. An absolute data bind's path starts with its view model's
ID (`DataContext::tryGetViewModelProperty`), so an instance of another view
model resolves none of them, even with matching property names. A relative
(name-based) bind, which the Rive editor writes when a file is set to create
them, looks each step up by name through the file's manifest
(`DataContext::tryGetRelativeViewModelProperty`), so it resolves against any
view model with matching names; the runtime's `relative_data_bind_path.riv`
shows both. The tab says binds may not resolve under a pick that isn't the
default. Only the default auto-binds; another view model is bound with
`SetViewModel` once the artboard exists. A view model binds to the state
machine, so an artboard without one of its own can't pick. The runtime gives
such an artboard an "Auto Generated State Machine", but the preview asks for
the default state machine, which it isn't, so nothing binds. A pick whose
view model a reimport removed falls back to the default.

### List rows

The View Model tab shows a list's items, from the file or added since. A
list property doesn't say what it holds (Rive lists can mix view models),
so the definitions can't, and the editor asks the command queue. For each
index up to the owner's list size it references the item
(`FRiveCommandBuilder::RefListViewModel`, the list form of a nested
reference) with a listener of its own, then asks for the item's view model
and instance names (`RequestViewModelName`, `RequestViewModelInstanceName`).
The queue answers in order, so the instance's name ends an item. Once every
item has answered, the probe references are released on the next game
thread task, since their listeners may be the ones answering.
`FRiveFileEditor::FListRead` holds a read's references and listeners.

Only items added in the editor can be edited. An added item is the view
model the editor made (`CreateViewModelByName`) and appended with
`AppendToList`, which binds it to its owner, so its edits wake the preview.
A file's item is shown through a view-only view model that references it
(`InitializeReferenced` with a list index); it isn't bound to the owner,
since nothing edits it, and still hears Rive's changes. Everything inside a
view-only item is view-only too, nested lists included.

Item names don't say which items the editor added, so it keeps their
positions (`FPreviewList::Added`): an append goes at the end, a removal
shifts later items down, a clear forgets them. Each of its edits records
the size Rive will report. Rive reports a list's new size after any change,
and the owner broadcasts `OnViewModelChanged` once it has it; the editor
re-reads a list when that size differs from its last read's. A reported
size the editor's edits didn't predict means Rive changed the list itself,
so the editor forgets which items it added and shows them view-only. A
change that keeps the size, such as a swap made by Rive, isn't picked up
until the next read.

### Binding Log

The Binding Log tab (`FRiveBindingLog`, in `RiveEditor`) lists what the
preview's data binding did. Each line also goes to `LogRiveDataBinding`,
prefixed with the asset's name, since the Output Log is shared by every
editor. There are three kinds of line:

- **Bindings**, logged by `FRiveFileEditor`: an instance bound, an artboard
  or state machine picked, the preview restarted.
- **Preview edits**, made in the View Model tab and marked "(preview)".
- **Changes from Rive**: values Rive changed itself, such as an animated
  property bound target-to-source.

The tab keeps the latest 5,000 lines and rebuilds its list at most once per
frame, so a value animating every frame stays cheap. The Output Log keeps
every line.

The log watches every view model the View Model tab shows, through the field
change delegates (`AddFieldValueChangedDelegate`). Triggers aren't field
notifies, so each trigger gets a `URiveBindingLogTriggerListener` bound to
its delegate. A field change can't tell who made it, so the View Model tab
wraps its own edits in `FRiveBindingLog::FScopedEdit`:

- Changes inside a scope are the tab's edits. They make one line when the
  scope ends: reset all is one scope, so it logs one line.
- Rive echoes each set back a frame or more later, out of step with a drag.
  Each edited value is kept as a pending echo for a few seconds. A change
  that matches one is dropped, along with any older pending echoes.
- Anything else that changes a value is Rive's own change.
- Repeated edits of one value within a second, a drag for example, update
  one line, which goes to the output log once it settles.

Values are tracked per instance, not per object, since several
`URiveViewModel` objects can view one instance. A change only one of them
has heard is logged once.

## Future work

### Directional focus entry, exit and restore

The `proposed/directional-focus-api` branch proposes runtime APIs that would
replace the plugin's simpler behaviour. Its own docs live under
`packages/runtime_unreal/docs/focus_entry/` on that branch
(`README.md`, `FOCUS_RESTORE.md`).

| Today | With the proposal | Where it plugs in |
|---|---|---|
| Entering always focuses the first stop | `FocusManager::focusFrom(source, direction)`: the stop nearest the widget focus came from. The source is the previous widget's rect (`NativeOnFocusChanging` has its path), mapped into artboard space the way pointer events are. Slate doesn't say which direction moved focus, so the proposal records the last navigation key. | `URiveWidget::NativeOnFocusReceived`, beside `FRiveStateMachine::FocusFirst` |
| Returning by SetFocus or window reactivation also starts at the first stop | `FocusManager::resumeFocus()` returns to the node `suspendFocus` remembered | `URiveWidget::NativeOnFocusReceived` |
| Losing focus forgets the focused node | `FocusManager::suspendFocus()` blurs the same way, so the caret still stops, but remembers the node | `URiveWidget::NativeOnFocusLost`, in place of `ClearFocus` |
| Leaving searches from the whole widget's rect, so on a large artboard focus can leave for a neighbour level with the artboard's centre rather than with the focused item | Search from the focused item's on-screen rect with `FHittestGrid::FindNextFocusableWidget`, and return the result as an explicit `FNavigationReply` | `URiveWidget::FinishNavigation`, in place of the plain replay |

`FocusFirst` would stay as the fallback when neither `focusFrom` nor
`resumeFocus` finds a stop.
