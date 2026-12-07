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

## Opciones nuevas por coche

- En los ajustes USB, **Este coche** puede heredar la configuración de la emisora, preguntar al conectar o elegir joystick, almacenamiento o conexión serie. Los accesos explícitos de mantenimiento y del editor pasan por sus propias rutas. Los coches guardados antes del cambio heredan la preferencia de la emisora. [EdgeTX #7956](https://github.com/EdgeTX/edgetx/pull/7956)
- Los scripts pueden usar `model.setUserData(app, clave, valor)` y `model.getUserData(app, clave)` para guardar y leer texto o números del coche activo. El archivo admite hasta 50 entradas, con claves completas de hasta 64 bytes y valores de texto de hasta 255 bytes. La lista de coches puede leer las cabeceras sin cambiar los datos del coche activo. [EdgeTX #7562](https://github.com/EdgeTX/edgetx/pull/7562)
- Cada salida puede usar un mando, interruptor, trim o variable global como fuente del mínimo, máximo o subtrim. El valor numérico sigue disponible como respaldo. Si los límites de las fuentes se cruzan, se aplican los límites numéricos. Los límites de viaje normales y extendidos se respetan. [EdgeTX #7861](https://github.com/EdgeTX/edgetx/pull/7861)

## Tamaño, telemetría y controles en RC1

- El firmware comparte implementaciones de los controles LVGL para reducir el código repetido y usa las rutinas de formato y conversión en precisión simple de EdgeTX 3. La compilación ARM comprueba que no enlace las rutinas pesadas de `scanf` y conversión doble de Newlib. El paquete instalable conserva la imagen de 2 MiB. [#8132](https://github.com/EdgeTX/edgetx/pull/8132) · [#7257](https://github.com/EdgeTX/edgetx/pull/7257)
- Los sensores calculados aceptan variables globales, incluidas las invertidas, como fuentes. Los números de sensor guardados conservan su significado. [#2096](https://github.com/EdgeTX/edgetx/pull/2096)
- El widget **Salidas** permite configurar el primer y último canal. Las opciones existentes se conservan en su posición y los diseños guardados llegan por defecto hasta el último canal. [#7098](https://github.com/EdgeTX/edgetx/pull/7098)
- La emisora confirma el borrado desde el menú de una entrada o mezcla y marca las referencias a curvas sin definir, incluidas las invertidas. [#7111](https://github.com/EdgeTX/edgetx/pull/7111) · [#8117](https://github.com/EdgeTX/edgetx/pull/8117)
- Lua puede configurar y eliminar sensores, consultar si la pantalla táctil acepta toques y establecer la intensidad de la vibración. La lista de herramientas puede abrir scripts compilados `.luac`. [#8105](https://github.com/EdgeTX/edgetx/pull/8105) · [#7647](https://github.com/EdgeTX/edgetx/pull/7647) · [#3408](https://github.com/EdgeTX/edgetx/pull/3408) · [#8025](https://github.com/EdgeTX/edgetx/pull/8025)

## Validación física y migraciones pendientes

La identificación de compatibilidad sigue siendo EdgeTX 2.12.5. Las opciones por coche de esta rama se guardan como campos YAML opcionales. La prueba con la NB4 original confirmó la actualización normal de la compilación del PR #73, el arranque en Inicio, los coches y ajustes visibles y el enlace con un receptor ya emparejado. Quedan la prueba de esta integración en la NB4+, la restauración de una copia real y la medición de repintados en la NB4 original. Revisaremos las correcciones de la etiqueta RC2 cuando esté disponible. [PR #73](https://github.com/GastonGelhorn/apextx/pull/73)
