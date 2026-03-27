#!/bin/bash

mkdir -p www/img

cat > www/index.html <<'EOF'
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<title>Servidor C</title>
<link rel="stylesheet" href="style.css">
</head>
<body>

<h1>Servidor HTTP em C</h1>
<p>Se você está vendo esta página, o servidor está funcionando.</p>

<img src="img/logo.svg" width="120">

<p><a href="about.html">Sobre</a></p>

<button onclick="carregar()">Carregar JSON</button>

<pre id="saida"></pre>

<script src="script.js"></script>
</body>
</html>
EOF

cat > www/about.html <<'EOF'
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<title>Sobre</title>
<link rel="stylesheet" href="style.css">
</head>
<body>

<h1>Sobre o servidor</h1>

<p>Este site está sendo servido por um servidor HTTP escrito em C.</p>

<a href="/">Voltar</a>

</body>
</html>
EOF

cat > www/style.css <<'EOF'
body {
    font-family: sans-serif;
    margin: 40px;
    background: #f4f4f4;
}

h1 {
    color: #333;
}

button {
    padding: 10px;
    font-size: 16px;
}

pre {
    background: white;
    padding: 10px;
    border: 1px solid #ccc;
}
EOF

cat > www/script.js <<'EOF'
async function carregar() {
    const r = await fetch("data.json")
    const j = await r.json()

    document.getElementById("saida").textContent =
        JSON.stringify(j, null, 2)
}
EOF

cat > www/data.json <<'EOF'
{
  "server": "C Static Server",
  "version": "1.0",
  "status": "ok",
  "features": [
    "static files",
    "html",
    "css",
    "javascript",
    "json"
  ]
}
EOF

cat > www/img/logo.svg <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" width="120" height="120">
<rect width="120" height="120" fill="#2c3e50"/>
<text x="60" y="70" font-size="50" text-anchor="middle" fill="white">C</text>
</svg>
EOF

echo "Site criado em ./www"