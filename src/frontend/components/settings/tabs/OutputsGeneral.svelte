<script lang="ts">
    import { onMount } from "svelte"
    import { Main } from "../../../../types/IPC/Main"
    import { requestMain, sendMain } from "../../../IPC/main"
    import { activePopup, alertMessage, autoOutput, os, special } from "../../../stores"
    import MaterialToggleSwitch from "../../inputs/MaterialToggleSwitch.svelte"
    import Tip from "../../main/Tip.svelte"

    function updateSpecial(value: any, key: string, allowEmpty = false) {
        special.update((a) => {
            if (!allowEmpty && !value) delete a[key]
            else a[key] = value

            return a
        })
    }

    // native output engine (Windows; applied at next launch, see electron EngineProgram.ts)
    let engine = { available: false, on: false, forced: false, problem: "" }
    onMount(() => requestMain(Main.ENGINE_STATE, undefined, (state) => (engine = state)))

    function toggleEngine(e: any) {
        engine.on = e.detail
        sendMain(Main.SET_STORE_VALUE, { file: "config", key: "nativeEngine", value: engine.on })

        alertMessage.set("settings.restart_for_change")
        activePopup.set("alert")
    }
</script>

<Tip type="info" value="tips.global_options" bottom={20} />

<MaterialToggleSwitch label="settings.auto_output" checked={$autoOutput} defaultValue={false} on:change={(e) => autoOutput.set(e.detail)} />
<!-- apparently doesn't work on some versions of macOS -->
{#if $os.platform !== "darwin" || $special.hideCursor}
    <MaterialToggleSwitch label="settings.hide_cursor_in_output" checked={$special.hideCursor} defaultValue={false} on:change={(e) => updateSpecial(e.detail, "hideCursor")} />
{/if}
{#if engine.available}
    <MaterialToggleSwitch label="settings.native_engine" checked={engine.on || engine.forced} disabled={engine.forced} defaultValue={false} on:change={toggleEngine} />
    {#if engine.problem}
        <Tip type="warning" value="settings.native_engine_problem" />
        <p class="problem">{engine.problem}</p>
    {/if}
{/if}

<style>
    .problem {
        text-align: center;
        font-size: 0.8em;
        opacity: 0.7;
    }
</style>
