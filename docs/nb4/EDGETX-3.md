# Compatibilidad de ApexTX v2 con EdgeTX 3

Referencia upstream examinada: [`7ca48c49816e0020e7994c0711490ccb37bed76c`](https://github.com/EdgeTX/edgetx/commit/7ca48c49816e0020e7994c0711490ccb37bed76c), en la rama `3.0`, posterior a `v3.0.0-rc1`.

## Cambios adaptados a Noble

- [#8164](https://github.com/EdgeTX/edgetx/pull/8164): corrige avisos al compilar el simulador SDL.
- [#8147](https://github.com/EdgeTX/edgetx/pull/8147): ajusta la casilla de la lista interactiva al tamaño de la pantalla.
- [#8198](https://github.com/EdgeTX/edgetx/pull/8198): comprueba los límites de los índices de curva. Conserva el control de expo y diferencial propio de Noble y añade la prueba upstream.
- [#8179](https://github.com/EdgeTX/edgetx/pull/8179) y [#8200](https://github.com/EdgeTX/edgetx/pull/8200): corrigen eventos duplicados y los botones anterior y siguiente de las páginas Lua.

La variante Noble ya conserva coches ante `radio.yml` ausente o corrupto (#8189), refresca el widget al mostrarlo (#8204), mantiene la barra superior visible al editarla (#8216) y aplica el trim firmado a las fuentes invertidas (#7779). El menú unificado incorpora el acceso a ajustes por pulsación larga y espera a que se suelte el toque antes de aceptar el siguiente (#8065, #8174).

El cambio de arranque del mezclador #8167 corrige transiciones de modos de vuelo, que están desactivados en las dos Noble. El arreglo de QSPI #8194 corresponde a un controlador distinto del SPI NOR de las Noble.

## Prototipo de integración con EdgeTX 3

El prototipo utiliza el simulador WASI, los generadores de hardware y varios controladores de la rama `3.0`. Ambas Noble arrancan en Chromium con el mismo perfil inicial que usa el editor de Flasher. Los mandos de dirección, gatillo, freno, trims e interruptores pasan por el firmware simulado. El almacenamiento del navegador se mantiene separado por modelo.

La descripción de cada variante conserva su pin de vibración. Los controladores preservan la identidad USB de ApexTX, la señal de LEDs de Noble y el formato persistente de los coches. Se incorpora el cálculo de velocidad vertical a partir de la presión para sensores FlySky iBUS e iBUS2. [EdgeTX #8036](https://github.com/EdgeTX/edgetx/pull/8036)

CI compila un módulo WASI para cada modelo, prueba el arranque y los mandos en Chromium y archiva el sitio para pruebas. El sitio requiere los encabezados de aislamiento de origen que sirven Vite y el archivo `web/public/_headers`.

## Validación física y migraciones pendientes

La identificación de versión de compatibilidad sigue siendo EdgeTX 2.12.5 mientras se validan los formatos de almacenamiento. Los ajustes de salida dependientes de fuentes, el almacenamiento de datos de Lua por coche y otros cambios que amplían el formato requieren migraciones propias. La aceptación en radio incluye restaurar una copia real, verificar RF, carga, pantalla, vibración y LEDs, y medir los repintados en la NB4 original.
