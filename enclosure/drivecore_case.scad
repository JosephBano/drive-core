// DriveCore Enclosure v0 (Parametric, FDM-ready for Elegoo Neptune 4 Pro)
// Unidades en milímetros (mm). Ajustar medidas con pie de rey al recibir módulos físicos.

/* [Vista / Exportación] */
// "both" = base + tapa listas para imprimir sin soportes
// "base" = solo caja inferior
// "lid"  = solo tapa superior (invertida para cama de impresión)
// "assembly" = vista ensamblada para inspección visual
render_part = "both"; // [both, base, lid, assembly]

/* [Dimensiones internas de la caja] */
inner_length = 96.0;
inner_width  = 68.0;
inner_height = 34.0;

wall          = 2.4;
floor_thick   = 2.4;
lid_thick     = 2.4;
corner_radius = 4.0;
fit_clearance = 0.35; // Holgura FDM para encaje de tapa

/* [Tornillería M3 de cierre] */
screw_boss_d   = 7.2;
screw_tap_d    = 2.8; // M3 autorroscante en PETG/ASA (o 4.2 para inserto térmico M3)
screw_clear_d  = 3.4; // Paso libre M3 en tapa
screw_head_d   = 6.2; // Cabeza M3
screw_head_h   = 1.4;

/* [Ventana OLED 0.96" I2C (SSD1306) en la tapa] */
oled_win_w     = 25.0; // Área visible pantalla
oled_win_h     = 14.0;
oled_offset_x  = -12.0; // Desplazamiento desde el centro en X
oled_offset_y  = 2.0;   // Desplazamiento desde el centro en Y
oled_mount_dx  = 23.5;  // Separación horizontal centros M2
oled_mount_dy  = 24.0;  // Separación vertical centros M2
oled_post_d    = 4.6;
oled_post_hole = 1.9;   // Tornillo M2
oled_post_h    = 3.0;

/* [Rejilla acústica para buzzer en la tapa] */
buzzer_offset_x = 24.0;
buzzer_offset_y = 2.0;
buzzer_hole_d   = 2.4;

/* [Recortes laterales en la base] */
// Puerto USB / alimentación (pared izquierda, X-)
usb_cut_w  = 13.0;
usb_cut_h  = 8.5;
usb_cut_z  = 9.0;  // Centro desde el fondo interior

// Ranura microSD (pared derecha, X+)
sd_cut_w   = 16.5;
sd_cut_h   = 4.8;
sd_cut_z   = 12.0;
sd_cut_y   = -8.0;

// Switch deslizante MUTE (pared frontal, Y-)
sw_cut_w   = 10.5;
sw_cut_h   = 5.5;
sw_cut_z   = 14.0;
sw_cut_x   = -18.0;

/* [Soportes internos ESP32 DevKitC v4 (referencia)] */
esp_standoff_h = 5.0;
esp_standoff_d = 5.0;
esp_hole_d     = 2.2;
esp_dx         = 49.0; // Separación X aproximada de perforaciones DevKitC
esp_dy         = 23.0; // Separación Y aproximada
esp_offset_x   = -12.0;
esp_offset_y   = 4.0;

/* [Calidad de malla] */
$fn = 48;

// Dimensiones externas derivadas
outer_length = inner_length + 2 * wall;
outer_width  = inner_width  + 2 * wall;
base_height  = inner_height + floor_thick;

// Posición de los 4 postes M3 en esquinas internas
boss_x = inner_length / 2 - screw_boss_d / 2;
boss_y = inner_width  / 2 - screw_boss_d / 2;

module rounded_box(l, w, h, r) {
    linear_extrude(height = h)
        offset(r = r)
            offset(r = -r)
                square([l, w], center = true);
}

module corner_positions() {
    for (sx = [-1, 1], sy = [-1, 1]) {
        translate([sx * boss_x, sy * boss_y, 0])
            children();
    }
}

module base_shell() {
    difference() {
        union() {
            // Cuerpo exterior redondeado
            rounded_box(outer_length, outer_width, base_height, corner_radius);
        }

        // Cavidad interna
        translate([0, 0, floor_thick])
            rounded_box(inner_length, inner_width, inner_height + 1.0,
                        max(1.0, corner_radius - wall));

        // Recorte USB / alimentación (pared izquierda, X-)
        translate([-outer_length / 2, 0, floor_thick + usb_cut_z])
            cube([wall * 3, usb_cut_w, usb_cut_h], center = true);

        // Recorte ranura microSD (pared derecha, X+)
        translate([outer_length / 2, sd_cut_y, floor_thick + sd_cut_z])
            cube([wall * 3, sd_cut_w, sd_cut_h], center = true);

        // Recorte switch deslizante MUTE (pared frontal, Y-)
        translate([sw_cut_x, -outer_width / 2, floor_thick + sw_cut_z])
            cube([sw_cut_w, wall * 3, sw_cut_h], center = true);

        // Ranuras de ventilación pasiva (pared trasera, Y+)
        for (i = [-2 : 2]) {
            translate([i * 9.0, outer_width / 2, floor_thick + inner_height * 0.55])
                cube([3.2, wall * 3, 12.0], center = true);
        }
    }

    // 4 postes de esquina para tornillos M3
    difference() {
        corner_positions()
            translate([0, 0, floor_thick])
                cylinder(d = screw_boss_d, h = inner_height - 2.2);

        corner_positions()
            translate([0, 0, floor_thick + 2.0])
                cylinder(d = screw_tap_d, h = inner_height);
    }

    // Soportes elevados para la placa ESP32
    difference() {
        for (sx = [-1, 1], sy = [-1, 1]) {
            translate([esp_offset_x + sx * esp_dx / 2,
                       esp_offset_y + sy * esp_dy / 2,
                       floor_thick])
                cylinder(d = esp_standoff_d, h = esp_standoff_h);
        }
        for (sx = [-1, 1], sy = [-1, 1]) {
            translate([esp_offset_x + sx * esp_dx / 2,
                       esp_offset_y + sy * esp_dy / 2,
                       floor_thick + 1.0])
                cylinder(d = esp_hole_d, h = esp_standoff_h + 1.0);
        }
    }
}

module lid_shell() {
    lip_h = 2.0;
    lip_l = inner_length - 2 * fit_clearance;
    lip_w = inner_width  - 2 * fit_clearance;
    lip_t = 1.6;

    difference() {
        union() {
            // Placa superior de la tapa
            rounded_box(outer_length, outer_width, lid_thick, corner_radius);

            // Labio interno de alineación (apunta hacia Z+ en vista de impresión invertida)
            translate([0, 0, lid_thick])
                difference() {
                    rounded_box(lip_l, lip_w, lip_h, max(1.0, corner_radius - wall));
                    translate([0, 0, -0.5])
                        rounded_box(lip_l - 2 * lip_t, lip_w - 2 * lip_t, lip_h + 1.0,
                                    max(0.5, corner_radius - wall - lip_t));
                    // Despejar zonas de los 4 postes M3
                    corner_positions()
                        translate([0, 0, -0.5])
                            cylinder(d = screw_boss_d + 1.2, h = lip_h + 1.0);
                }

            // 4 postes internos M2 para sujetar el módulo OLED 0.96"
            for (sx = [-1, 1], sy = [-1, 1]) {
                translate([oled_offset_x + sx * oled_mount_dx / 2,
                           oled_offset_y + sy * oled_mount_dy / 2,
                           lid_thick])
                    cylinder(d = oled_post_d, h = oled_post_h);
            }
        }

        // Ventana rectangular de la pantalla OLED
        translate([oled_offset_x, oled_offset_y, lid_thick / 2])
            cube([oled_win_w, oled_win_h, lid_thick + 4.0], center = true);

        // Perforaciones M2 en los postes del OLED
        for (sx = [-1, 1], sy = [-1, 1]) {
            translate([oled_offset_x + sx * oled_mount_dx / 2,
                       oled_offset_y + sy * oled_mount_dy / 2,
                       lid_thick + 0.6])
                cylinder(d = oled_post_hole, h = oled_post_h + 1.0);
        }

        // Rejilla acústica del buzzer (patrón circular de 5 orificios)
        translate([buzzer_offset_x, buzzer_offset_y, -0.5]) {
            cylinder(d = buzzer_hole_d, h = lid_thick + 2.0);
            for (a = [0 : 90 : 270]) {
                rotate([0, 0, a])
                    translate([4.5, 0, 0])
                        cylinder(d = buzzer_hole_d, h = lid_thick + 2.0);
            }
        }

        // 4 orificios pasantes M3 con avellanado en la cara externa (Z = 0)
        corner_positions() {
            translate([0, 0, -0.5])
                cylinder(d = screw_clear_d, h = lid_thick + lip_h + 2.0);
            translate([0, 0, -0.01])
                cylinder(d = screw_head_d, h = screw_head_h);
        }
    }
}

// Selección de renderizado
if (render_part == "base") {
    base_shell();
} else if (render_part == "lid") {
    lid_shell();
} else if (render_part == "assembly") {
    base_shell();
    translate([0, 0, base_height + lid_thick])
        rotate([180, 0, 0])
            lid_shell();
} else {
    // "both": base y tapa en plano Z=0 listas para laminar en Neptune 4 Pro
    translate([-(outer_length / 2 + 6), 0, 0])
        base_shell();
    translate([+(outer_length / 2 + 6), 0, 0])
        lid_shell();
}
