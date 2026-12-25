<script lang="ts">
    import { Main } from "../../../../types/IPC/Main"
    import { sendMain } from "../../../IPC/main"
    import { activePopup, popupData, special, version } from "../../../stores"
    import T from "../../helpers/T.svelte"
    import HRule from "../../input/HRule.svelte"
    import MaterialButton from "../../inputs/MaterialButton.svelte"
    import { registerPopupSubmit } from "../../../utils/popup"
    import { isCustomBuild } from "../../../utils/versions"

    // the official download does not have the changes of a custom build
    const customBuild = isCustomBuild($version)
    registerPopupSubmit(customBuild ? close : download)

    let changelog = ($popupData.changelog || "").replaceAll("\r\n", "<br>").replaceAll("-", "•")
    let latestVersion = $popupData.latestVersion

    function download() {
        const isBeta = latestVersion.includes("-beta")
        sendMain(Main.URL, isBeta ? "https://github.com/ChurchApps/FreeShow/releases" : "https://freeshow.app/?download")
        close()
    }

    function close() {
        activePopup.set(null)
        popupData.set({})
    }
</script>

{#if customBuild}
    <p class="custom_build">v{$version} → v{latestVersion}</p>
    <p class="custom_build"><T id="about.custom_build" /></p>
{:else if $special.autoUpdates}
    <div class="auto_update">
        <T id="about.download_auto" />
    </div>

    <HRule title="setup.or" />
{/if}

{#if !customBuild}
    <MaterialButton variant="contained" icon="download" on:click={download}>
        <T id="about.download_latest" />
    </MaterialButton>
{/if}

<div class="changelog">
    <h3 style="color: var(--text);text-decoration: underline solid var(--secondary);"><T id="about.changes" /></h3>
    {@html changelog}
</div>

<style>
    .custom_build {
        max-width: 650px;
        white-space: normal;
    }

    .auto_update {
        max-width: 650px;
        font-size: 0.9em;
    }

    .changelog {
        margin-top: 20px;
        max-height: 300px;
        overflow-y: auto;

        padding: 20px;
        background-color: var(--primary-darker);
        border-radius: 8px;
    }
</style>
