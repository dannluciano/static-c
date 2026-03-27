async function carregar() {
    const r = await fetch("data.json")
    const j = await r.json()

    document.getElementById("saida").textContent =
        JSON.stringify(j, null, 2)
}
