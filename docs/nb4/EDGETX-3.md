# Compatibilidad de ApexTX v2 con EdgeTX 3

Referencia upstream examinada: [`7ca48c49816e0020e7994c0711490ccb37bed76c`](https://github.com/EdgeTX/edgetx/commit/7ca48c49816e0020e7994c0711490ccb37bed76c), en la rama `3.0`, posterior a `v3.0.0-rc1`.

## Cambios adaptados a Noble

- [#8164](https://github.com/EdgeTX/edgetx/pull/8164): corrige avisos al compilar el simulador SDL.
- [#8147](https://github.com/EdgeTX/edgetx/pull/8147): ajusta la casilla de la lista interactiva al tamaño de la pantalla.
- [#8198](https://github.com/EdgeTX/edgetx/pull/8198): comprueba los límites de los índices de curva. Conserva el control de expo y diferencial propio de Noble y añade la prueba upstream.
- [#8179](https://github.com/EdgeTX/edgetx/pull/8179) y [#8200](https://github.com/EdgeTX/edgetx/pull/8200): corrigen eventos duplicados y los botones anterior y siguiente de las páginas Lua.

La variante Noble ya conserva coches ante `radio.yml` ausente o corrupto (#8189), refresca el widget al mostrarlo (#8204), mantiene la barra superior visible al editarla (#8216) y aplica el trim firmado a las fuentes invertidas (#7779). El menú unificado incorpora el acceso a ajustes por pulsación larga y espera a que se suelte el toque antes de aceptar el siguiente (#8065, #8174).

El cambio de arranque del mezclador #8167 corrige transiciones de modos de vuelo, que están desactivados en las dos Noble. El arreglo de QSPI #8194 corresponde a un controlador distinto del SPI NOR de las Noble.

## Integración completa pendiente

La base de estos paquetes sigue siendo EdgeTX 2.12.5. La compilación experimental del simulador WASI de 3.0 revela incompatibilidades en la descripción de hardware de la NB4 original, los tamaños de las estructuras persistentes y el ciclo de vida de las vistas. La descripción de NB4+ de upstream sirve como referencia. Las señales, la NOR, la radiofrecuencia y el formato de los coches de ambas variantes requieren verificación con sus respectivas compilaciones antes de generar una imagen de prueba basada en 3.0.
