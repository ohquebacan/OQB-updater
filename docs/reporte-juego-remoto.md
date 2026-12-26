# Juego remoto (24-dic-2026)

Rama `feat/juego-remoto`, sin publicar.

**Hecho:** sección propia en el menú, debajo de Nexus USB, según `docs/mockup-juego-remoto/`. Instala NX Remote Play (de ElectroTamp, GPL-2.0) apagado, lo enciende y apaga, muestra ID y clave, quién está conectado, permite sacar a alguien, cambiar códigos, actualizar y quitar. El menú pasa a 9 entradas de 50 px de alto (antes 57).

**Diseño:** la sala, tal como el mockup aprobado: portada, sala cerrada, sala abierta y puestos J1, J2 y J3. La portada, la consola, el control, la llave y el router salen de las imágenes de referencia (`docs/mockup-juego-remoto/3d/*-referencia.*`); las que usa la app están en `resources/remoto/` (1,5 MB).

**Consola de la sala:** `consola.png` lleva los tres controles en gris y encima van `consola_1`, `consola_2` y `consola_3` según los puestos ocupados. El morado de J3 se hizo a partir del control de J1; no venía en la imagen.

**Probado:** compila en Docker y las doce imágenes van dentro del `.nro`. Las funciones de dibujo se corrieron en la Mac con datos de prueba, en español e inglés, y coinciden con el mockup. La descarga fijada responde y su SHA-256 coincide.

**Ojo al compilar:** si solo cambian archivos de `resources/`, `docker_build.sh` no vuelve a empaquetar. Hay que borrar antes `OQB-updater.nro`.

**Sin probar en consola:** la pantalla, instalar, conectarse, sacar, quitar y la convivencia con Nexus y OpenPak.

**Volver atrás:** «Quitar NX Remote Play» y reiniciar. Si la consola no enciende, borrar en la PC `/atmosphere/contents/4E5852656D6F7465`.
