# Probar ApexTX v2 en NB4 y NB4+

En **Actions**, abre una ejecución correcta de `apextx-v2-beta`. Descarga el
Flasher para tu ordenador y el paquete para tu modelo de Noble. Dentro de
cada artefacto, `COMMIT` identifica la revisión y `SHA256SUMS` contiene los
checksums. Elige artefactos de la misma ejecución.

## Instalar la versión de prueba

1. Abre el Flasher de pruebas. En **Probar ApexTX v2**, elige el ZIP de la emisora.
   Para que aparezca el selector, apaga la emisora y enciéndela manteniendo
   pulsado el botón hundido de la empuñadura. Conecta un cable USB de datos.
2. Espera a que termine la copia verificada de los 2 MiB internos y los 8 MiB
   externos. Flasher la guarda en `ApexTX-updates/trials` dentro de tu carpeta
   de usuario. **Descargar ZIP** permite conservar otra copia de las memorias.
   La copia es privada y puede contener ajustes y datos del equipo.
3. Reinicia en **ApexTX Update**, lee la versión desde Flasher y confirma la
   instalación. Trata cualquier desconexión que se produzca al reiniciar como
   un cambio de modo. Sigue las instrucciones de Flasher si pide volver a ROM DFU.
4. Comprueba Home, tus coches y ajustes, y que los receptores siguen enlazados.

## Volver al ApexTX anterior

Conecta la misma emisora en ROM DFU y abre el Flasher de pruebas en el ordenador
que hizo la copia. Flasher busca la sesión por identidad. Confirma **Restaurar el
ApexTX anterior** y continúa cada vez que solicite reiniciar en ROM DFU. Al
final se releen las dos memorias y se comparan con la copia original. Conserva
la carpeta de la sesión, junto con los archivos del Flasher. El ZIP de la copia
puede recuperar los archivos de memoria si conservas esa sesión.

Esta restauración recupera los ajustes y archivos del momento de la copia.
La instalación inicial desde FlySky y la vuelta a FlySky se hacen con el
Flasher público.
