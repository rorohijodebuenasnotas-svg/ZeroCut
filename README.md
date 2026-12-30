# ZeroCut

**ZeroCut** es un editor de video local de arquitectura híbrida (**HTML5 + C11**) diseñado para edición ágil, control real sobre el hardware y distribución directa sin intermediarios.

> **Estado del proyecto:** `v0.1.1-beta` (Pre-release). Distribuido únicamente vía **AppImage** (Linux x86_64) y **APK sin firmar** (Android) en GitHub Releases.

---

## Características principales

- **Arquitectura híbrida HTML5 + C11:** Interfaz web local desacoplada de un núcleo nativo en C11 para mantener respuesta fluida en línea de tiempo y operaciones de procesamiento.
- **Aceleración por hardware:** Enfoque en rutas nativas (como **VAAPI / Intel Arc** en entornos Linux compatibles) para reducir carga de CPU en previsualización y exportación.
- **Salvaguardas de hardware:** Contención térmica y operativa mediante topes de uso (incluyendo límites conservadores tipo *Neural Engine caps*) para evitar *throttling* agresivo o cierres en sesiones largas.
- **Edición local sin tiendas cerradas:** Sin dependencias de Play Store ni cuotas artificiales de publicación.

---

## Descargas (`v0.1.1-beta`)

Puedes obtener los binarios directamente desde la sección de [Releases](../../releases):

| Plataforma | Archivo | Notas |
| :--- | :--- | :--- |
| **Linux (x86_64)** | `ZeroCut-0.1.1-beta-LINUX.x86_64.AppImage` | Paquete portable (enfocado en Debian/KDE y entornos con VAAPI). |
| **Android** | `ZeroCut-0.1.1-Android.ARM64.apk` | **Build sin firmar** para pruebas directas / *sideload*. |

---

